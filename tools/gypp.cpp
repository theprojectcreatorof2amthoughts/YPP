#include "ypp/lexer.hpp"
#include "ypp/token.hpp"
#include "runtime.h"

#include <algorithm>
#include <cerrno>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>
#ifndef _WIN32
#include <sys/wait.h>
#include <unistd.h>
#else
#include <io.h>
#include <process.h>
#endif

namespace {
struct Value {
    std::string ir;
    bool string_value{false};
};

struct Function {
    std::string name;
    std::vector<std::string> params;
    std::string body;
    bool is_main{false};
};

class LLVMCompiler {
public:
    explicit LLVMCompiler(std::vector<ypp::Token> tokens) : tokens_(std::move(tokens)) {}

    bool compile(std::string& result) {
        while (!atEnd()) {
            if (check(ypp::TokenKind::Directive)) {
                const auto directive = advance();
                if (directive.lexeme.rfind("!#entryuse <inout>", 0) != 0) {
                    runtime_fallback_required_ = true;
                    fail(directive, "requires the full Y++ runtime");
                    return false;
                }
                continue;
            }
            if (!matchWord("dodef")) {
                runtime_fallback_required_ = true;
                fail(peek(), "requires top-level declarations supported by the Y++ runtime");
                return false;
            }
            if (!parseFunction()) return false;
        }
        if (functions_.empty()) { error_ = "no dodef functions were found"; return false; }

        std::ostringstream out;
        out << "; LLVM IR generated directly by gy++ (no C source stage)\n"
               "source_filename = \"Y++\"\n"
               "declare i32 @printf(ptr, ...)\n"
               "declare double @fmod(double, double)\n";
        for (const auto& call : calls_) {
            if (!function_names_.count(call.first) && call.first != "fmod")
                out << "declare double @" << call.first << "(" << parameterTypes(call.second) << ")\n";
        }
        out << "@.fmt.str = private unnamed_addr constant [4 x i8] c\"%s\\0A\\00\"\n"
               "@.fmt.num = private unnamed_addr constant [7 x i8] c\"%.15g\\0A\\00\"\n"
               "@.fmt.str.inline = private unnamed_addr constant [3 x i8] c\"%s\\00\"\n"
               "@.fmt.num.inline = private unnamed_addr constant [6 x i8] c\"%.15g\\00\"\n";
        for (std::size_t i=0;i<strings_.size();++i) {
            const std::string escaped=llvmString(strings_[i]);
            out << "@.str." << i << " = private unnamed_addr constant [" << (strings_[i].size()+1) << " x i8] c\"" << escaped << "\"\n";
        }
        out << "\n";
        for (const auto& fn : functions_) out << fn.body << "\n";
        result=out.str();
        return true;
    }

    const std::string& error() const { return error_; }

    std::string diagnostic(const std::string& filename, const std::string& source) const {
        if (error_line_ == 0) return filename + ": error: " + error_;

        const std::size_t line_start = error_offset_ == 0
            ? std::string::npos : source.rfind('\n', error_offset_ - 1);
        const std::size_t start = line_start == std::string::npos ? 0 : line_start + 1;
        const std::size_t newline = source.find('\n', start);
        std::size_t end = newline == std::string::npos ? source.size() : newline;
        if (end > start && source[end - 1] == '\r') --end;
        const std::string source_line = source.substr(start, end - start);

        auto visual_width = [](const std::string& value) {
            std::size_t width = 0;
            for (char c : value) width = c == '\t' ? ((width / 8) + 1) * 8 : width + 1;
            return width;
        };
        auto expand_tabs = [](const std::string& value) {
            std::string expanded;
            std::size_t column = 0;
            for (char c : value) {
                if (c == '\t') {
                    const std::size_t spaces = 8 - (column % 8);
                    expanded.append(spaces, ' ');
                    column += spaces;
                } else {
                    expanded.push_back(c);
                    ++column;
                }
            }
            return expanded;
        };

        const std::size_t offset_in_line = error_offset_ >= start
            ? std::min(error_offset_ - start, source_line.size()) : 0;
        const std::size_t caret_column = visual_width(source_line.substr(0, offset_in_line));
        std::size_t marker_length = error_length_ == 0 ? 1 : error_length_;
        if (offset_in_line + marker_length > source_line.size())
            marker_length = source_line.size() > offset_in_line ? source_line.size() - offset_in_line : 1;
        marker_length = std::max<std::size_t>(1, visual_width(source_line.substr(offset_in_line, marker_length)));

        const std::string line_number = std::to_string(error_line_);
        std::ostringstream out;
        out << filename << ':' << error_line_ << ':' << error_column_ << ": error: " << error_ << '\n';
        out << std::string(line_number.size() + 1, ' ') << " | " << expand_tabs(source_line) << '\n';
        out << std::string(line_number.size() + 1, ' ') << " | "
            << std::string(caret_column, ' ') << '^'
            << std::string(marker_length > 1 ? marker_length - 1 : 0, '~');
        return out.str();
    }

    bool runtimeFallbackRequired() const { return runtime_fallback_required_; }

private:
    const ypp::Token& peek(std::size_t n=0) const {
        const auto i=current_+n;
        return tokens_[i<tokens_.size()?i:tokens_.size()-1];
    }
    bool atEnd() const { return peek().kind==ypp::TokenKind::End; }
    bool check(ypp::TokenKind k) const { return peek().kind==k; }
    bool checkWord(const char* w) const { return check(ypp::TokenKind::Identifier)&&peek().lexeme==w; }
    ypp::Token advance() { if(!atEnd()) return tokens_[current_++]; return peek(); }
    bool match(ypp::TokenKind k) { if(!check(k)) return false; advance(); return true; }
    bool matchWord(const char* w) { if(!checkWord(w)) return false; advance(); return true; }
    bool expect(ypp::TokenKind k,const char* msg) { if(match(k)) return true; fail(peek(),msg); return false; }
    void fail(const ypp::Token& t,const std::string& msg) {
        if(!error_.empty()) return;
        error_ = msg;
        error_line_ = t.location.line;
        error_column_ = t.location.column;
        error_offset_ = t.location.offset;
        error_length_ = t.lexeme.size();
    }
    static std::string parameterTypes(std::size_t n) {
        if(!n) return "";
        std::string s;
        for(std::size_t i=0;i<n;++i) { if(i) s+=", "; s+="double"; }
        return s;
    }
    static std::string llvmString(const std::string& s) {
        std::ostringstream o;
        for(unsigned char c:s) {
            if(c>=32 && c<=126 && c!='"' && c!='\\') o<<static_cast<char>(c);
            else { const char* h="0123456789ABCDEF"; o<<'\\'<<h[c>>4]<<h[c&15]; }
        }
        o<<"\\00"; return o.str();
    }
    std::size_t internString(const std::string& s) {
        for(std::size_t i=0;i<strings_.size();++i) if(strings_[i]==s) return i;
        strings_.push_back(s); return strings_.size()-1;
    }
    static std::string decodeString(const std::string& token) {
        std::string out;
        for(std::size_t i=1;i+1<token.size();++i) {
            if(token[i]=='\\' && i+2<token.size()) {
                ++i;
                switch(token[i]) { case 'n':out+='\n';break; case 'r':out+='\r';break; case 't':out+='\t';break; case '0':out+='\0';break; default:out+=token[i];break; }
            } else out+=token[i];
        }
        return out;
    }
    std::string temp() { return "%v"+std::to_string(++temp_id_); }
    std::string emit(const std::string& instruction) { const auto v=temp(); body_<<"  "<<v<<" = "<<instruction<<"\n"; return v; }
    bool parseFunction() {
        if(!check(ypp::TokenKind::Identifier)) { fail(peek(),"expected a function name after dodef"); return false; }
        Function fn; fn.name=advance().lexeme; fn.is_main=(fn.name=="main");
        if(function_names_.count(fn.name)) { fail(peek(),"duplicate function '"+fn.name+"'"); return false; }
        if(!expect(ypp::TokenKind::LeftParen,"expected '(' after function name")) return false;
        if(!check(ypp::TokenKind::RightParen)) {
            do {
                if(!check(ypp::TokenKind::Identifier)) { fail(peek(),"expected parameter name"); return false; }
                auto p=advance().lexeme;
                if(std::find(fn.params.begin(),fn.params.end(),p)!=fn.params.end()) { fail(peek(),"duplicate parameter '"+p+"'"); return false; }
                fn.params.push_back(p);
            } while(match(ypp::TokenKind::Comma));
        }
        if(!expect(ypp::TokenKind::RightParen,"expected ')' after parameters")) return false;
        if(fn.is_main && !fn.params.empty()) { fail(peek(),"main must not declare parameters"); return false; }
        if(!expect(ypp::TokenKind::LeftBrace,"expected '{' before function body")) return false;
        function_names_.insert(fn.name);
        function_arities_[fn.name] = fn.params.size();
        body_.str(""); body_.clear(); variables_.clear(); terminated_=false; temp_id_=0;
        body_<<"define "<<(fn.is_main?"i32":"double")<<" @"<<fn.name<<"(";
        for(std::size_t i=0;i<fn.params.size();++i) { if(i) body_<<", "; body_<<"double %arg"<<i; }
        body_<<") {\nentry:\n";
        for(std::size_t i=0;i<fn.params.size();++i) {
            const auto slot="%slot."+fn.params[i];
            body_<<"  "<<slot<<" = alloca double\n  store double %arg"<<i<<", ptr "<<slot<<"\n";
            variables_[fn.params[i]]=slot;
        }
        while(!atEnd()&&!check(ypp::TokenKind::RightBrace)) {
            if(!parseStatement()) return false;
        }
        if(!expect(ypp::TokenKind::RightBrace,"expected '}' after function body")) return false;
        match(ypp::TokenKind::Semicolon); // Function declaration braces may be followed by an optional semicolon.
        if(!terminated_) body_<<"  ret "<<(fn.is_main?"i32 0":"double 0.0")<<"\n";
        body_<<"}\n";
        fn.body=body_.str(); functions_.push_back(std::move(fn)); return true;
    }
    bool parseStatement() {
        if(matchWord("stash")) {
            if(!check(ypp::TokenKind::Identifier)) { fail(peek(),"expected variable name after stash"); return false; }
            const auto name=advance().lexeme;
            if(variables_.count(name)) { fail(peek(),"duplicate local variable '"+name+"'"); return false; }
            const auto slot="%slot."+name;
            body_<<"  "<<slot<<" = alloca double\n";
            std::string value="0.0";
            if(check(ypp::TokenKind::Operator)&&peek().lexeme=="=") {
                advance(); Value v; if(!parseExpression(v,0)||v.string_value) { runtime_fallback_required_ = true; if(error_.empty()) fail(peek(),"string locals require the full Y++ runtime"); return false; } value=v.ir;
            }
            if(!expect(ypp::TokenKind::Semicolon,"expected ';' after stash declaration")) return false;
            body_<<"  store double "<<value<<", ptr "<<slot<<"\n"; variables_[name]=slot; return true;
        }
        if(matchWord("give")||matchWord("stat")) {
            const bool status=tokens_[current_-1].lexeme=="stat";
            Value v; if(!parseExpression(v,0)||v.string_value) { runtime_fallback_required_ = true; if(error_.empty()) fail(peek(),"string returns require the full Y++ runtime"); return false; }
            if(!expect(ypp::TokenKind::Semicolon,"expected ';' after return")) return false;
            if(status) { auto n=emit("fptosi double "+v.ir+" to i32"); body_<<"  ret i32 "<<n<<"\n"; }
            else body_<<"  ret double "<<v.ir<<"\n";
            terminated_=true; return true;
        }
        if(check(ypp::TokenKind::Identifier)&&peek().lexeme=="ytd"&&peek(1).kind==ypp::TokenKind::Colon&&peek(2).kind==ypp::TokenKind::Colon&&peek(3).kind==ypp::TokenKind::Identifier&&peek(3).lexeme=="yout") {
            advance();advance();advance();advance();
            if(!check(ypp::TokenKind::Operator)||peek().lexeme!="||") { fail(peek(),"expected '||' after ytd::yout"); return false; }
            advance(); Value v; if(!parseExpression(v,2)) return false;
            if(!check(ypp::TokenKind::Operator)||peek().lexeme!="||") { fail(peek(),"expected '||' after yout value"); return false; }
            advance(); const bool nl=matchWord("finl");
            if(!expect(ypp::TokenKind::Semicolon,"expected ';' after yout")) return false;
            if(v.string_value) {
                const auto fmt=nl?"@.fmt.str":"@.fmt.str.inline";
                const auto len=nl?4:3;
                body_<<"  call i32 (ptr, ...) @printf(ptr getelementptr inbounds (["<<len<<" x i8], ptr "<<fmt<<", i32 0, i32 0), ptr "<<v.ir<<")\n";
            } else {
                const auto fmt=nl?"@.fmt.num":"@.fmt.num.inline";
                const auto len=nl?7:6;
                body_<<"  call i32 (ptr, ...) @printf(ptr getelementptr inbounds (["<<len<<" x i8], ptr "<<fmt<<", i32 0, i32 0), double "<<v.ir<<")\n";
            }
            return true;
        }
        if(check(ypp::TokenKind::Identifier)&&peek(1).kind==ypp::TokenKind::Operator&&peek(1).lexeme=="=") {
            const auto name=advance().lexeme; advance();
            auto it=variables_.find(name); if(it==variables_.end()) { fail(peek(),"assignment to unknown variable '"+name+"'"); return false; }
            Value v; if(!parseExpression(v,0)||v.string_value) { runtime_fallback_required_ = true; if(error_.empty()) fail(peek(),"string assignments require the full Y++ runtime"); return false; }
            if(!expect(ypp::TokenKind::Semicolon,"expected ';' after assignment")) return false;
            body_<<"  store double "<<v.ir<<", ptr "<<it->second<<"\n"; return true;
        }
        if(check(ypp::TokenKind::Identifier) &&
           (peek().lexeme=="when" || peek().lexeme=="else" || peek().lexeme=="repeatwhile" ||
            peek().lexeme=="lpdo" || peek().lexeme=="num" || peek().lexeme=="dec" ||
            peek().lexeme=="define" || peek().lexeme=="funemp" ||
            peek().lexeme=="class" || peek().lexeme=="defer" || peek().lexeme=="escape")) {
            runtime_fallback_required_ = true;
            fail(peek(),"statement requires the full Y++ runtime");
            return false;
        }
        if(check(ypp::TokenKind::Identifier) &&
           peek(1).kind==ypp::TokenKind::Semicolon &&
           !variables_.count(peek().lexeme)) {
            const auto name=advance().lexeme;
            advance();
            auto function=function_arities_.find(name);
            if(function==function_arities_.end()) {
                runtime_fallback_required_=true;
                fail(peek(),"bare function calls to imported or external functions require the full Y++ runtime");
                return false;
            }
            if(function->second!=0) {
                fail(peek(),"function '"+name+"' requires arguments and cannot be called without parentheses");
                return false;
            }
            if(name=="main") body_<<"  call i32 @main()\\n";
            else body_<<"  call double @"<<name<<"()\\n";
            calls_.emplace(name,0);
            return true;
        }
        if(check(ypp::TokenKind::Identifier)) {
            Value v; if(!parseExpression(v,0)) return false;
            if(!expect(ypp::TokenKind::Semicolon,"expected ';' after expression")) return false;
            return true;
        }
        runtime_fallback_required_ = true;
        fail(peek(),"statement requires the full Y++ runtime"); return false;
    }
    static int precedence(const std::string& op) {
        if(op=="=="||op=="!="||op=="<"||op==">"||op=="<="||op==">=") return 1;
        if(op=="+"||op=="-") return 2;
        if(op=="*"||op=="/"||op=="%") return 3;
        return -1;
    }
    bool parseExpression(Value& result,int minp) {
        Value lhs; if(!parsePrimary(lhs)) return false;
        while(check(ypp::TokenKind::Operator)) {
            const auto op=peek().lexeme; const int p=precedence(op); if(p<minp) break; advance();
            Value rhs; if(!parseExpression(rhs,p+1)) return false;
            if(lhs.string_value||rhs.string_value) { runtime_fallback_required_ = true; fail(peek(),"string expressions require the full Y++ runtime"); return false; }
            std::string ins;
            if(op=="+") ins="fadd";
            else if(op=="-") ins="fsub";
            else if(op=="*") ins="fmul";
            else if(op=="/") ins="fdiv";
            else if(op=="%") { lhs.ir=emit("call double @fmod(double "+lhs.ir+", double "+rhs.ir+")"); continue; }
            else {
                std::string pred=op=="=="?"oeq":op=="!="?"one":op=="<"?"olt":op==">"?"ogt":op=="<="?"ole":"oge";
                auto cmp=emit("fcmp "+pred+" double "+lhs.ir+", "+rhs.ir);
                lhs.ir=emit("uitofp i1 "+cmp+" to double"); continue;
            }
            lhs.ir=emit(ins+" double "+lhs.ir+", "+rhs.ir);
        }
        result=std::move(lhs); return true;
    }
    bool parsePrimary(Value& out) {
        if(match(ypp::TokenKind::LeftParen)) { if(!parseExpression(out,0)) return false; return expect(ypp::TokenKind::RightParen,"expected ')'"); }
        if(check(ypp::TokenKind::Operator)&&(peek().lexeme=="-"||peek().lexeme=="+")) {
            const auto op=advance().lexeme; Value v; if(!parsePrimary(v)||v.string_value) return false;
            if(op=="-") v.ir=emit("fneg double "+v.ir);
            out=std::move(v);
            return true;
        }
        if(check(ypp::TokenKind::Number)) { auto n=advance().lexeme; if(n.find_first_of(".eE")==std::string::npos) n+=".0"; out={n,false}; return true; }
        if(check(ypp::TokenKind::String)) {
            const auto s=decodeString(advance().lexeme); const auto idx=internString(s);
            out={"getelementptr inbounds (["+std::to_string(s.size()+1)+" x i8], ptr @.str."+std::to_string(idx)+", i32 0, i32 0)",true}; return true;
        }
        if(check(ypp::TokenKind::Identifier)) {
            const auto name=advance().lexeme;
            if(name=="true") { out={"1.0",false}; return true; }
            if(name=="false") { out={"0.0",false}; return true; }
            if(match(ypp::TokenKind::LeftParen)) {
                std::vector<Value> args;
                if(!check(ypp::TokenKind::RightParen)) do {
                    Value a; if(!parseExpression(a,0)||a.string_value) { runtime_fallback_required_ = true; if(error_.empty()) fail(peek(),"string arguments require the full Y++ runtime"); return false; } args.push_back(a);
                } while(match(ypp::TokenKind::Comma));
                if(!expect(ypp::TokenKind::RightParen,"expected ')' after arguments")) return false;
                auto ins=calls_.emplace(name,args.size()); if(!ins.second&&ins.first->second!=args.size()) { fail(peek(),"inconsistent argument count for '"+name+"'"); return false; }
                std::ostringstream call; call<<"call double @"<<name<<"(";
                for(std::size_t i=0;i<args.size();++i) { if(i) call<<", "; call<<"double "<<args[i].ir; }
                call<<")"; out={emit(call.str()),false}; return true;
            }
            auto it=variables_.find(name); if(it==variables_.end()) { fail(peek(),"unknown variable or function '"+name+"'"); return false; }
            out={emit("load double, ptr "+it->second),false}; return true;
        }
        fail(peek(),"expected numeric expression or string literal"); return false;
    }

    std::vector<ypp::Token> tokens_;
    std::size_t current_{0},temp_id_{0};
    std::string error_;
    std::size_t error_line_{0}, error_column_{0}, error_offset_{0}, error_length_{0};
    bool runtime_fallback_required_{false};
    std::ostringstream body_;
    std::map<std::string,std::size_t> calls_;
    std::map<std::string,std::size_t> function_arities_;
    std::set<std::string> function_names_;
    std::map<std::string,std::string> variables_;
    std::vector<std::string> strings_;
    std::vector<Function> functions_;
    bool terminated_{false};
};


std::string llvmBytes(const std::string& value) {
    std::ostringstream out;
    for (unsigned char c : value) {
        if (c >= 32 && c <= 126 && c != '"' && c != '\\') out << static_cast<char>(c);
        else {
            const char* hex = "0123456789ABCDEF";
            out << '\\' << hex[c >> 4] << hex[c & 15];
        }
    }
    out << "\\00";
    return out.str();
}
bool sourceDeclaresMain(const std::string& source) {
    const auto tokens = ypp::Lexer(source).scan();
    for (std::size_t i = 0; i + 2 < tokens.size(); ++i) {
        if ((tokens[i].lexeme == "dodef" || tokens[i].lexeme == "funemp") &&
            tokens[i + 1].kind == ypp::TokenKind::Identifier &&
            tokens[i + 1].lexeme == "main" &&
            tokens[i + 2].kind == ypp::TokenKind::LeftParen)
            return true;
    }
    return false;
}

std::string runtimeWrapperIR(const std::string& source, const std::string& path) {
    const std::string encoded_source = llvmBytes(source);
    const std::string encoded_path = llvmBytes(path);
    const bool is_entry = sourceDeclaresMain(source);
    std::ostringstream ir;
    ir << "; LLVM IR registration unit for the full Y++ runtime\n"
       << "source_filename = \"Y++ runtime compatibility wrapper\"\n"
       << "declare i32 @ypp_runtime_register_source(ptr, ptr, i32)\n"
       << "@.ypp.source = private unnamed_addr constant [" << source.size() + 1
       << " x i8] c\"" << encoded_source << "\"\n"
       << "@.ypp.path = private unnamed_addr constant [" << path.size() + 1
       << " x i8] c\"" << encoded_path << "\"\n"
       << "define internal void @ypp_register_source() {\nentry:\n"
       << "  %registered = call i32 @ypp_runtime_register_source(ptr getelementptr inbounds (["
       << source.size() + 1 << " x i8], ptr @.ypp.source, i32 0, i32 0), ptr getelementptr inbounds (["
       << path.size() + 1 << " x i8], ptr @.ypp.path, i32 0, i32 0), i32 " << (is_entry ? 1 : 0) << ")\n"
       << "  ret void\n}\n"
       << "@llvm.global_ctors = appending global [1 x { i32, ptr, ptr }] "
       << "[{ i32, ptr, ptr } { i32 65535, ptr @ypp_register_source, ptr null }]\n";
    if (is_entry) {
        ir << "declare i32 @ypp_runtime_run_registered_sources()\n"
           << "define i32 @main() {\nentry:\n"
           << "  %status = call i32 @ypp_runtime_run_registered_sources()\n"
           << "  ret i32 %status\n}\n";
    }
    return ir.str();
}

struct FunctionRange {
    std::size_t begin;
    std::size_t end;
};

bool stderrIsTerminal() {
#ifdef _WIN32
    return _isatty(_fileno(stderr)) != 0;
#else
    return isatty(STDERR_FILENO) != 0;
#endif
}

enum class ColorMode { Auto, Always, Never };

bool useDiagnosticColors(ColorMode mode) {
    if (mode == ColorMode::Always) return true;
    if (mode == ColorMode::Never) return false;
    return std::getenv("NO_COLOR") == nullptr && stderrIsTerminal();
}

void emitUnusedVariableWarnings(const std::string& filename,
                                const std::string& source,
                                const std::vector<ypp::Token>& tokens,
                                bool color) {
    std::vector<FunctionRange> functions;
    for (std::size_t i = 0; i + 2 < tokens.size(); ++i) {
        if (tokens[i].kind != ypp::TokenKind::Identifier ||
            (tokens[i].lexeme != "dodef" && tokens[i].lexeme != "funemp" &&
             tokens[i].lexeme != "define"))
            continue;
        if (tokens[i + 1].kind != ypp::TokenKind::Identifier ||
            tokens[i + 2].kind != ypp::TokenKind::LeftParen)
            continue;

        std::size_t cursor = i + 3;
        int paren_depth = 1;
        while (cursor < tokens.size() && paren_depth > 0) {
            if (tokens[cursor].kind == ypp::TokenKind::LeftParen) ++paren_depth;
            else if (tokens[cursor].kind == ypp::TokenKind::RightParen) --paren_depth;
            ++cursor;
        }
        if (paren_depth != 0 || cursor >= tokens.size() ||
            tokens[cursor].kind != ypp::TokenKind::LeftBrace)
            continue;

        const std::size_t open = cursor++;
        int brace_depth = 1;
        while (cursor < tokens.size() && brace_depth > 0) {
            if (tokens[cursor].kind == ypp::TokenKind::LeftBrace) ++brace_depth;
            else if (tokens[cursor].kind == ypp::TokenKind::RightBrace) --brace_depth;
            ++cursor;
        }
        if (brace_depth == 0) functions.push_back({open + 1, cursor - 1});
    }

    for (const auto& function : functions) {
        for (std::size_t i = function.begin; i + 1 < function.end; ++i) {
            const bool belongs_to_nested_function = std::any_of(
                functions.begin(), functions.end(), [&](const FunctionRange& other) {
                    return other.begin >= function.begin && other.end <= function.end &&
                           (other.begin != function.begin || other.end != function.end) &&
                           i >= other.begin && i < other.end;
                });
            if (belongs_to_nested_function) continue;
            if (tokens[i].kind != ypp::TokenKind::Identifier ||
                (tokens[i].lexeme != "stash" && tokens[i].lexeme != "num" &&
                 tokens[i].lexeme != "dec") ||
                tokens[i + 1].kind != ypp::TokenKind::Identifier)
                continue;

            const std::string& name = tokens[i + 1].lexeme;
            bool read = false;
            for (std::size_t j = i + 2; j < function.end; ++j) {
                if (tokens[j].kind != ypp::TokenKind::Identifier ||
                    tokens[j].lexeme != name)
                    continue;
                // A member name (object.name) is not a read of this local.
                if (j > 0 && tokens[j - 1].kind == ypp::TokenKind::Dot) continue;
                // A plain assignment target is a write, not a read.
                if (j + 1 < tokens.size() &&
                    tokens[j + 1].kind == ypp::TokenKind::Operator &&
                    tokens[j + 1].lexeme == "=")
                    continue;
                read = true;
                break;
            }
            if (!read) {
                const auto& location = tokens[i + 1].location;
                const char* cyan = color ? "\x1b[36m" : "";
                const char* yellow = color ? "\x1b[33m" : "";
                const char* reset = color ? "\x1b[0m" : "";
                std::cerr << cyan << filename << ':' << location.line << ':' << location.column
                          << reset << ": " << yellow << "warning:" << reset
                          << " unused variable '" << name << "'\n";

                const std::size_t previous_newline = location.offset == 0
                    ? std::string::npos : source.rfind('\n', location.offset - 1);
                const std::size_t line_start = previous_newline == std::string::npos
                    ? 0 : previous_newline + 1;
                const std::size_t newline = source.find('\n', line_start);
                const std::size_t line_end = newline == std::string::npos
                    ? source.size() : newline;
                std::string line = source.substr(line_start, line_end - line_start);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                std::cerr << "  " << location.line << " | " << line << "\n"
                          << "    | ";
                for (std::size_t column = 1; column < location.column; ++column)
                    std::cerr << (column - 1 < line.size() && line[column - 1] == '\t' ? '\t' : ' ');
                std::cerr << yellow << '^' << reset << "\n";
            }
        }
    }
}

std::string shellQuote(const std::string& value) {
#ifdef _WIN32
    std::string quoted = "\"" ;
    for (char c : value) {
        if (c == '"') quoted += "\\\"";
        else quoted += c;
    }
    quoted += '"';
    return quoted;
#else
    std::string quoted = "'";
    for (char c : value) {
        if (c == '\'') quoted += "'\\''";
        else quoted += c;
    }
    quoted += "'";
    return quoted;
#endif
}

std::string clangTargetTriple(const char* clang) {
    const std::string command = shellQuote(clang ? clang : "clang++") + " -dumpmachine";
#ifdef _WIN32
    FILE* pipe = _popen(command.c_str(), "r");
#else
    FILE* pipe = popen(command.c_str(), "r");
#endif
    if (!pipe) return {};
    std::string triple;
    char buffer[256];
    while (std::fgets(buffer, sizeof(buffer), pipe)) triple += buffer;
#ifdef _WIN32
    const int status = _pclose(pipe);
#else
    const int status = pclose(pipe);
#endif
    if (status != 0) return {};
    while (!triple.empty() && std::isspace(static_cast<unsigned char>(triple.back())))
        triple.pop_back();
    const auto first = triple.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    triple.erase(0, first);
    if (triple.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.+-") != std::string::npos)
        return {};
    return triple;
}

bool addTargetTriple(std::string& ir, const std::string& triple) {
    const auto source = ir.find("source_filename = ");
    if (source == std::string::npos) return false;
    ir.insert(source, "target triple = \"" + triple + "\"\n");
    return true;
}

std::string runtimeArchivePath(const char* argv0) {
    if (const char* configured = std::getenv("GYPP_RUNTIME_LIBRARY"); configured && *configured)
        return configured;
#ifdef GYPP_RUNTIME_LIBRARY_PATH
    const std::string configured_path = GYPP_RUNTIME_LIBRARY_PATH;
#else
    const std::string configured_path;
#endif
    auto exists = [](const std::string& path) {
        std::ifstream file(path, std::ios::binary);
        return static_cast<bool>(file);
    };
    if (!configured_path.empty() && exists(configured_path)) return configured_path;
    const std::string executable = argv0 ? argv0 : "";
    const auto slash = executable.find_last_of("/\\");
    const std::string directory = slash == std::string::npos ? "." : executable.substr(0, slash);
    std::vector<std::string> candidates;
    candidates.push_back("/usr/ylib/runtime/libypp_runtime.a");
    candidates.push_back("/usr/local/ylib/runtime/libypp_runtime.a");
    candidates.push_back(directory + "/../lib/libypp_runtime.a");
    candidates.push_back(directory + "/../lib/ypp_runtime.lib");
    candidates.push_back(directory + "/libypp_runtime.a");
    candidates.push_back(directory + "/ypp_runtime.lib");
    for (const auto& candidate : candidates) if (exists(candidate)) return candidate;
    return configured_path;
}

bool hasExt(const std::string& s,const std::string& e) { return s.size()>=e.size()&&s.compare(s.size()-e.size(),e.size(),e)==0; }
std::string defaultOutput(const std::string& path) {
    auto p=path.find_last_of("/\\"); auto base=p==std::string::npos?path:path.substr(p+1);
    auto d=base.find_last_of('.'); if(d!=std::string::npos&&d!=0) base.resize(d); return base;
}
#ifndef _WIN32
int run(char* const argv[]) {
    pid_t pid=fork(); if(pid<0) { std::cerr<<"gy++: cannot start "<<argv[0]<<": "<<std::strerror(errno)<<"\n"; return 127; }
    if(pid==0) { execvp(argv[0],argv); std::cerr<<"gy++: cannot execute "<<argv[0]<<": "<<std::strerror(errno)<<"\n"; _exit(127); }
    int status=0; if(waitpid(pid,&status,0)<0) return 127;
    if(WIFEXITED(status)) return WEXITSTATUS(status);
    if(WIFSIGNALED(status)) return 128+WTERMSIG(status);
    return 1;
}
#else
int run(char* const argv[]) { auto r=_spawnvp(_P_WAIT,argv[0],const_cast<const char* const*>(argv)); if(r==-1) { std::cerr<<"gy++: cannot execute "<<argv[0]<<": "<<std::strerror(errno)<<"\n"; return 127; } return static_cast<int>(r); }
#endif
}

int main(int argc,char** argv) {
    const char* clang=std::getenv("LLVM_CLANGXX"); if(!clang||!*clang) clang="clang++";
    std::vector<std::string> inputs,flags; std::string output; bool compileOnly=false; bool warn_all=false;
    ColorMode color_mode = ColorMode::Auto;
    for(int i=1;i<argc;++i) {
        std::string a=argv[i];
        if(a=="--help"||a=="-h") {
            std::cout<<"gy++ - Y++ LLVM native compiler\nUsage: gy++ source.ysrpp [-c] [-o output.ysro] [options]\n       gy++ unit.ysro [unit.ysro ...] -o executable\nOptions: --clang++ PATH, --color=auto|always|never, -O0..-O3, -Wall, -Wextra, -Wpedantic, -Werror, -g, -c, --help, --version\nThe source backend emits LLVM IR directly; it does not generate C.\n"; return 0;
        }
        if(a=="--version") { std::cout<<"gy++ 0.4.0 (integrated LLVM IR backend)\n"; return 0; }
        if(a=="--color=always") color_mode = ColorMode::Always;
        else if(a=="--color=never") color_mode = ColorMode::Never;
        else if(a=="--color=auto") color_mode = ColorMode::Auto;
        else if(a=="-o") { if(++i>=argc) { std::cerr<<"gy++: missing output after -o\n"; return 2; } output=argv[i]; }
        else if(a=="--clang++") { if(++i>=argc) { std::cerr<<"gy++: missing path after --clang++\n"; return 2; } clang=argv[i]; }
        else if(a=="-c") compileOnly=true;
        else if(a=="-g"||a=="-Wall"||a=="-Wextra"||a=="-Wpedantic"||a=="-Werror"||a.rfind("-Wno-",0)==0||a.rfind("-Werror=",0)==0||a=="-O0"||a=="-O1"||a=="-O2"||a=="-O3") { flags.push_back(a); if(a=="-Wall") warn_all=true; }
        else if(a.rfind("--xx-optimize=",0)==0) { const auto n=a.substr(14); if(n.size()!=1||n[0]<'0'||n[0]>'3') { std::cerr<<"gy++: invalid optimization "<<a<<"\n"; return 2; } flags.push_back("-O"+n); }
        else if(a=="--xx-warn-all") { flags.push_back("-Wall"); warn_all=true; }
        else if(a=="--xx-warn-extra") flags.push_back("-Wextra");
        else if(!a.empty()&&a[0]=='-') { std::cerr<<"gy++: unknown option '"<<a<<"'\n"; return 2; }
        else inputs.push_back(a);
    }
    if(inputs.empty()) { std::cerr<<"gy++: no input files\n"; return 2; }
    const bool source=hasExt(inputs[0],".ysrpp");
    if(source&&(inputs.size()!=1||std::any_of(inputs.begin(),inputs.end(),[](const auto& x){return !hasExt(x,".ysrpp");}))) { std::cerr<<"gy++: compile one source file at a time\n"; return 2; }
    if(compileOnly&&!source) { std::cerr<<"gy++: -c requires one .ysrpp source file\n"; return 2; }
    if(!source&&std::any_of(inputs.begin(),inputs.end(),[](const auto& x){return !hasExt(x,".ysro");})) { std::cerr<<"gy++: link inputs must be .ysro files\n"; return 2; }
    if(output.empty()) output=defaultOutput(inputs[0]);
    if(compileOnly&&!hasExt(output,".ysro")) output+=".ysro";
    if(!source) {
        const std::string runtime_archive = runtimeArchivePath(argv[0]);
        if (runtime_archive.empty()) {
            std::cerr << "gy++: error: cannot find libypp_runtime.a; set GYPP_RUNTIME_LIBRARY to its path\n";
            return 2;
        }
        std::vector<std::string> args{clang}; args.insert(args.end(),flags.begin(),flags.end());
        args.insert(args.end(),inputs.begin(),inputs.end());
        args.push_back(runtime_archive); args.push_back("-lm"); args.push_back("-o"); args.push_back(output);
        std::vector<char*> av; for(auto& s:args) av.push_back(s.data()); av.push_back(nullptr); return run(av.data());
    }
    std::ifstream in(inputs[0],std::ios::binary); if(!in) { std::cerr<<inputs[0]<<": error: cannot open source file\n"; return 2; }
    std::string src((std::istreambuf_iterator<char>(in)),{});
    const int validation_status = ypp_runtime_check_file_ex(inputs[0].c_str(), compileOnly ? 1 : 0);
    if (validation_status != 0) return validation_status;
    const std::string target_triple = clangTargetTriple(clang);
    if (target_triple.empty()) {
        std::cerr << "gy++: error: cannot determine the target triple from "
                  << clang << " -dumpmachine\\n";
        return 2;
    }
    ypp::Lexer lexer(src); const auto tokens=lexer.scan(); if(warn_all) emitUnusedVariableWarnings(inputs[0], src, tokens, useDiagnosticColors(color_mode)); LLVMCompiler compiler(tokens); std::string ir;
    bool used_runtime_fallback = false;
    if(!compiler.compile(ir)) {
        if (!compiler.runtimeFallbackRequired()) {
            std::cerr<<compiler.diagnostic(inputs[0],src)<<"\n";
            return 1;
        }
        ir = runtimeWrapperIR(src, inputs[0]);
        used_runtime_fallback = true;
    }
    if (!addTargetTriple(ir, target_triple)) {
        std::cerr << "gy++: error: generated LLVM IR is missing its source_filename directive\\n";
        return 2;
    }
    const std::string irPath=output+".gypp.ll";
    { std::ofstream out(irPath,std::ios::binary); if(!out||!(out<<ir)) { std::cerr<<irPath<<": error: cannot write LLVM IR\n"; return 2; } }
    std::vector<std::string> args{clang,"-x","ir"}; args.insert(args.end(),flags.begin(),flags.end());
    if(compileOnly) args.push_back("-c");
    args.push_back(irPath);
    if (!compileOnly && used_runtime_fallback) {
        const std::string runtime_archive = runtimeArchivePath(argv[0]);
        if (runtime_archive.empty()) {
            std::remove(irPath.c_str());
            std::cerr << "gy++: error: cannot find libypp_runtime.a; set GYPP_RUNTIME_LIBRARY to its path\n";
            return 2;
        }
        args.push_back("-x"); args.push_back("none"); args.push_back(runtime_archive);
    }
    if(!compileOnly) args.push_back("-lm");
    args.push_back("-o"); args.push_back(output);
    std::vector<char*> av; for(auto& s:args) av.push_back(s.data()); av.push_back(nullptr);
    const int status=run(av.data()); std::remove(irPath.c_str()); return status;
}
