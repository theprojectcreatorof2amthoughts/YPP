#define _POSIX_C_SOURCE 200809L
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <unistd.h>
#include <time.h>
#endif
#include "file_io.h"
#include "memory.h"
#include "embedded_libraries.h"
#include "runtime.h"

#define YPP_VERSION "0.2.0"

typedef enum {
    T_EOF, T_NAME, T_CUSTOM, T_NUMBER, T_STRING, T_LPAREN, T_RPAREN,
    T_COMMA, T_SEMI, T_PLUS, T_MINUS, T_STAR, T_SLASH, T_PERCENT,
    T_ASSIGN, T_EQ, T_NE, T_LT, T_LE, T_GT, T_GE, T_POWER, T_IDIV, T_CONCAT, T_OUTPUT, T_ERROR_OUTPUT,
    T_LIBINC, T_EMBEDDED_LIBRARY, T_ADEQUIT, T_YENABLE, T_YIMPORT, T_ENTRYUSE, T_STREAM, T_DOT, T_YTD_OP,
    T_LBRACE, T_RBRACE
} TokenKind;

typedef struct { TokenKind kind; char *text; double number; int line, column; } Token;
typedef struct { Token *items; size_t count, capacity, at; const char *path; unsigned block_depth, dodef_depth, funemp_depth, class_depth, function_depth; bool header_library; bool current_function_funemp; bool legacy_source; } Parser;
typedef struct Expr Expr;
typedef struct Stmt Stmt;
typedef struct Function Function;
typedef struct Env Env;
typedef struct Class Class;
typedef struct Object Object;

typedef enum { V_NIL, V_NUMBER, V_STRING, V_BOOL, V_FUNCTION, V_MEMORY, V_CLASS, V_OBJECT } ValueKind;
typedef struct {
    ValueKind kind;
    union { double number; char *string; bool boolean; Function *function; Memory *memory; Class *class_type; Object *object; } as;
} Value;

struct Function { char *name; char **params; size_t param_count; Stmt *body; Env *closure; bool dodef; bool funemp; };
struct Class { char *name; char *parent_name; Stmt *body; Env *closure; };
struct Object { Class *class_type; Env *fields; };
struct Env { char **names; Value *values; size_t count, capacity; Env *parent; Expr **deferred; size_t deferred_count, deferred_capacity; };

typedef enum { E_VALUE, E_VARIABLE, E_UNARY, E_BINARY, E_CALL, E_MEMBER } ExprKind;
struct Expr {
    ExprKind kind;
    int line;
    int column;
    union {
        Value value;
        char *name;
        struct { char *op; Expr *right; } unary;
        struct { char *op; Expr *left, *right; } binary;
        struct { Expr *callee; Expr **args; size_t count; } call;
        struct { Expr *object; char *name; } member;
    } as;
};

typedef enum { S_LOCAL, S_ASSIGN, S_EXPR, S_OUTPUT, S_ERROR_OUTPUT, S_MEMORY, S_INCLUDE,
               S_EMBEDDED_INCLUDE, S_ADEQUIT, S_YENABLE, S_YIMPORT,
               S_FUNCTION, S_RETURN, S_IF, S_WHILE, S_LPDO, S_BREAK, S_STATUS, S_STREAM_OUTPUT, S_STREAM_ERROR, S_STREAM_INPUT, S_FILE_SAVE, S_ENTRYUSE, S_CLASS, S_MEMBER_ASSIGN, S_TIMEO, S_DEFER } StmtKind;
struct Stmt {
    StmtKind kind;
    int line;
    int column;
    Stmt *next;
    union {
        struct { char *name; Expr *value; } variable;
        Expr *expression;
        struct { char *name; Expr *size; } memory;
        char *embedded_library;
        char *directive_path;
        struct { char *name; char **params; size_t count; Stmt *body; bool dodef; bool funemp; } function;
        struct { Expr *value; } returned;
        struct { Expr *condition; Stmt *yes, *no; } conditional;
        struct { Expr *condition; Stmt *body; } loop;
        struct { Stmt *init; Expr *condition; Stmt *update; Stmt *body; } lpdo;
        struct { char *name; char *parent_name; Stmt *body; } class_decl;
        struct { Expr *object; char *name; Expr *value; } member_assignment;
        struct { Expr *prompt; char *name; } stream_input;
        struct { Expr **values; size_t count; bool newline; } stream_output;
        struct { char *path; Expr *contents; bool has_contents; } file_save;
    } as;
};

static bool failed;
static unsigned diagnostic_count;
static int last_error_line;
static bool collecting_tokens;
static bool y_import_enabled;
static bool inout_enabled;
static bool err_enabled;
static bool filsv_enabled;
static bool extlib_enabled;
static int program_status;
static const char *active_path = "<input>";
static const char *active_source_text;

static bool diagnostics_color_enabled(void) {
    const char *no_color = getenv("NO_COLOR");
    if (no_color && *no_color) return false;
    const char *cli_color = getenv("CLICOLOR");
    if (cli_color && strcmp(cli_color, "0") == 0) return false;
    const char *term = getenv("TERM");
    if (term && strcmp(term, "dumb") == 0) return false;
    const char *force = getenv("CLICOLOR_FORCE");
    if (force && *force && strcmp(force, "0") != 0) return true;
#ifdef _WIN32
    return _isatty(_fileno(stderr)) != 0;
#else
    return isatty(STDERR_FILENO) != 0;
#endif
}

static void report_error_at(int line, int column, const char *message) {
    const bool color = diagnostics_color_enabled();
    const char *reset = color ? "\033[0m" : "";
    const char *location_color = color ? "\033[1;36m" : "";
    const char *error_color = color ? "\033[1;31m" : "";
    fprintf(stderr, "%s%s:%d%s: %serror%s: %s\n",
            location_color, active_path, line, reset, error_color, reset, message);
    if (active_source_text && line > 0) {
        const char *line_start = active_source_text;
        int current_line = 1;
        while (*line_start && current_line < line) {
            if (*line_start++ == '\n') ++current_line;
        }
        const char *line_end = line_start;
        while (*line_end && *line_end != '\n' && *line_end != '\r') ++line_end;
        if (line_end > line_start) {
            fprintf(stderr, "  %4d | %.*s\n       | ", line, (int)(line_end - line_start), line_start);
            int width = column > 0 ? column - 1 : 0;
            for (int i = 0; i < width; ++i) fputc(line_start[i] == '\t' ? '\t' : ' ', stderr);
            fprintf(stderr, "%s^%s\n", error_color, reset);
        }
    }
    ++diagnostic_count;
    last_error_line = line;
    if (!collecting_tokens) failed = true;
}

static void report_error(int line, const char *message) {
    report_error_at(line, 0, message);
}

static char *copy_range(const char *start, size_t length) {
    char *result = malloc(length + 1);
    if (!result) { fputs("out of memory\n", stderr); exit(2); }
    memcpy(result, start, length);
    result[length] = '\0';
    return result;
}


typedef struct YPPNativeEntry {
    char *name;
    YPPNativeFunction function;
    struct YPPNativeEntry *next;
} YPPNativeEntry;
static YPPNativeEntry *native_functions;

static YPPNativeEntry *find_native(const char *name) {
    for (YPPNativeEntry *entry = native_functions; entry; entry = entry->next)
        if (strcmp(entry->name, name) == 0) return entry;
    return NULL;
}

int ypp_register_native(const char *name, YPPNativeFunction function) {
    if (!name || !*name || !function ||
        !(isalpha((unsigned char)name[0]) || name[0] == '_')) return 0;
    for (const char *p = name + 1; *p; ++p)
        if (!(isalnum((unsigned char)*p) || *p == '_')) return 0;
    YPPNativeEntry *entry = find_native(name);
    if (entry) { entry->function = function; return 1; }
    entry = calloc(1, sizeof(*entry));
    if (!entry) return 0;
    entry->name = copy_range(name, strlen(name));
    entry->function = function;
    entry->next = native_functions;
    native_functions = entry;
    return 1;
}

static Value call_registered_native(const char *name, Value *args, size_t count, int line) {
    YPPNativeEntry *entry = find_native(name);
    if (!entry) return (Value){ .kind = V_NIL };
    YPPValue *native_args = count ? calloc(count, sizeof(*native_args)) : NULL;
    if (count && !native_args) { report_error(line, "out of memory preparing native call"); return (Value){ .kind = V_NIL }; }
    for (size_t i = 0; i < count; ++i) {
        switch (args[i].kind) {
            case V_NIL: native_args[i].kind = YPP_VALUE_VOID; break;
            case V_NUMBER: native_args[i].kind = YPP_VALUE_NUMBER; native_args[i].number_value = args[i].as.number; break;
            case V_STRING: native_args[i].kind = YPP_VALUE_STRING; native_args[i].string_value = args[i].as.string; break;
            case V_BOOL: native_args[i].kind = YPP_VALUE_BOOLEAN; native_args[i].boolean_value = args[i].as.boolean; break;
            default:
                free(native_args);
                report_error(line, "native functions accept only void, number, string, and boolean values");
                return (Value){ .kind = V_NIL };
        }
    }
    YPPValue result = { .kind = YPP_VALUE_VOID };
    char error[512] = {0};
    int okay = entry->function(native_args, count, &result, error, sizeof(error));
    free(native_args);
    if (!okay) {
        report_error(line, error[0] ? error : "native C++ function reported failure");
        return (Value){ .kind = V_NIL };
    }
    switch (result.kind) {
        case YPP_VALUE_VOID: return (Value){ .kind = V_NIL };
        case YPP_VALUE_NUMBER: return (Value){ .kind = V_NUMBER, .as.number = result.number_value };
        case YPP_VALUE_BOOLEAN: return (Value){ .kind = V_BOOL, .as.boolean = result.boolean_value != 0 };
        case YPP_VALUE_STRING:
            if (!result.string_value) { report_error(line, "native function returned a null string"); return (Value){ .kind = V_NIL }; }
            return (Value){ .kind = V_STRING, .as.string = copy_range(result.string_value, strlen(result.string_value)) };
        default:
            report_error(line, "native function returned an unsupported value kind");
            return (Value){ .kind = V_NIL };
    }
}

static void add_token(Parser *parser, Token token) {
    if (parser->count == parser->capacity) {
        parser->capacity = parser->capacity ? parser->capacity * 2 : 64;
        parser->items = realloc(parser->items, parser->capacity * sizeof(*parser->items));
        if (!parser->items) { fputs("out of memory\n", stderr); exit(2); }
    }
    parser->items[parser->count++] = token;
}

static bool is_name_start(char c) { return isalpha((unsigned char)c) || c == '_'; }
static bool is_name_char(char c) { return isalnum((unsigned char)c) || c == '_'; }

static void tokenize(Parser *parser, const char *source) {
    const char *cursor = source;
    const char *line_start = source;
    int line = 1;
    unsigned diagnostics_before = diagnostic_count;
    collecting_tokens = true;
    while (*cursor) {
        if (*cursor == '\n') { ++line; ++cursor; line_start = cursor; continue; }
        if (isspace((unsigned char)*cursor)) { ++cursor; continue; }
        if (cursor[0] == '#' && cursor[1] == '#') {
            while (*cursor && *cursor != '\n') ++cursor;
            continue;
        }
        Token token = { .line = line, .column = (int)(cursor - line_start) + 1 };
        if (cursor[0] == '!' && cursor[1] == '$') {
            cursor += 2;
            if (*cursor == '{') {
                ++cursor;
                size_t capacity = strlen(cursor) + 1;
                char *name = malloc(capacity);
                if (!name) { fputs("out of memory\n", stderr); exit(2); }
                size_t length = 0;
                while (*cursor && *cursor != '}' && *cursor != '\n') {
                    if (*cursor == '\\' && (cursor[1] == '}' || cursor[1] == '\\')) ++cursor;
                    name[length++] = *cursor++;
                }
                if (*cursor != '}') {
                    free(name);
                    report_error(line, "expected '}' to close custom variable name");
                    while (*cursor && *cursor != '\n') ++cursor;
                    continue;
                }
                ++cursor;
                if (length == 0) {
                    free(name);
                    report_error(line, "custom variable name cannot be empty");
                    while (*cursor && *cursor != '\n') ++cursor;
                    continue;
                }
                name[length] = '\0';
                token.kind = T_CUSTOM;
                token.text = name;
                add_token(parser, token);
                continue;
            }
            const char *start = cursor;
            if (!is_name_start(*cursor)) { report_error(line, "expected a name after !$ or a braced name after !${");
                    while (*cursor && *cursor != '\n') ++cursor;
                    continue; }
            while (is_name_char(*cursor)) ++cursor;
            token.kind = T_CUSTOM;
            token.text = copy_range(start, (size_t)(cursor - start));
            add_token(parser, token);
            continue;
        }
        if (cursor[0] == '!' && cursor[1] == '#') {
            cursor += 2;
            const char *start = cursor;
            while (is_name_char(*cursor)) ++cursor;
            size_t directive_length = (size_t)(cursor - start);
            if (directive_length == 7 && strncmp(start, "inptype", 7) == 0) {
                while (*cursor == ' ' || *cursor == '\t') ++cursor;
                if (*cursor != '(') {
                    report_error(line, "expected '(' after !#inptype");
                    while (*cursor && *cursor != '\n') ++cursor;
                    continue;
                }
                token.kind = T_NAME;
                token.text = copy_range("input", 5);
                add_token(parser, token);
                continue;
            }
            if (directive_length == 8 && strncmp(start, "entryuse", 8) == 0) {
                while (*cursor == ' ' || *cursor == '\t') ++cursor;
                if (*cursor++ != '<') { report_error(line, "expected '<entry-name>' after !#entryuse"); while (*cursor && *cursor != '\n') ++cursor; continue; }
                const char *entry_start = cursor;
                while (is_name_char(*cursor)) ++cursor;
                size_t entry_length = (size_t)(cursor - entry_start);
                if (entry_length == 0 || *cursor != '>') { report_error(line, "expected a valid entry name inside angle brackets"); while (*cursor && *cursor != '\n') ++cursor; continue; }
                ++cursor;
                token.kind = T_ENTRYUSE; token.text = copy_range(entry_start, entry_length); add_token(parser, token); continue;
            }
            if (directive_length == 7 && strncmp(start, "yenable", 7) == 0) {
                while (*cursor == ' ' || *cursor == '\t') ++cursor;
                if (*cursor++ != '=') { report_error(line, "expected '=' after !#yenable"); while (*cursor && *cursor != '\n') ++cursor; continue; }
                while (*cursor == ' ' || *cursor == '\t') ++cursor;
                if ((*cursor != '0' && *cursor != '1') || (cursor[1] && !isspace((unsigned char)cursor[1]) && cursor[1] != ';')) { report_error(line, "!#yenable expects 0 or 1"); while (*cursor && *cursor != '\n') ++cursor; continue; }
                token.kind = T_YENABLE; token.text = copy_range(cursor, 1); ++cursor; add_token(parser, token); continue;
            }
            if (directive_length == 7 && strncmp(start, "yimport", 7) == 0) {
                while (*cursor == ' ' || *cursor == '\t') ++cursor;
                if (*cursor != '\"') { report_error(line, "expected a quoted .ysrc path after !#yimport"); while (*cursor && *cursor != '\n') ++cursor; continue; }
                ++cursor; const char *path_start = cursor;
                while (*cursor && *cursor != '\"' && *cursor != '\n') ++cursor;
                if (*cursor != '\"' || cursor == path_start) { report_error(line, "expected a non-empty .ysrc path after !#yimport"); while (*cursor && *cursor != '\n') ++cursor; continue; }
                token.kind = T_YIMPORT; token.text = copy_range(path_start, (size_t)(cursor - path_start)); ++cursor; add_token(parser, token); continue;
            }
            if (directive_length == 6 && strncmp(start, "libinc", 6) == 0) {
                token.kind = T_LIBINC;
                token.text = copy_range(start, directive_length);
                add_token(parser, token);
                continue;
            }
            if (directive_length == 4 && strncmp(start, "adeq", 4) == 0) {
                while (*cursor == ' ' || *cursor == '\t') ++cursor;
                if (*cursor != '"') { report_error(line, "expected a quoted .yaq path after !#adeq");
                    while (*cursor && *cursor != '\n') ++cursor;
                    continue; }
                ++cursor;
                const char *path_start = cursor;
                while (*cursor && *cursor != '"' && *cursor != '\n') ++cursor;
                if (*cursor != '"' || cursor == path_start) { report_error(line, "expected a non-empty .yaq path");
                    while (*cursor && *cursor != '\n') ++cursor;
                    continue; }
                token.kind = T_ADEQUIT;
                token.text = copy_range(path_start, (size_t)(cursor - path_start));
                ++cursor;
                add_token(parser, token);
                continue;
            }
            if (directive_length != 6 || strncmp(start, "inclib", 6) != 0) {
                report_error(line, "unknown directive; expected !#libinc, !#adeq, or !#inclib");
                while (*cursor && *cursor != '\n') ++cursor;
                continue;
            }
            while (*cursor == ' ' || *cursor == '\t') ++cursor;
            if (*cursor != '%') { report_error(line, "expected '%' before embedded .hlypp library path");
                    while (*cursor && *cursor != '\n') ++cursor;
                    continue; }
            ++cursor;
            const char *path_start = cursor;
            while (*cursor && *cursor != '%' && *cursor != '\n') ++cursor;
            if (*cursor != '%' || cursor == path_start) {
                report_error(line, "expected a non-empty .hlypp path between '%' markers");
                while (*cursor && *cursor != '\n') ++cursor;
                continue;
            }
            token.kind = T_EMBEDDED_LIBRARY;
            token.text = copy_range(path_start, (size_t)(cursor - path_start));
            ++cursor;
            add_token(parser, token);
            continue;
        }
        if (strncmp(cursor, "ytd::", 5) == 0 && is_name_start(cursor[5])) {
            cursor += 5; const char *start = cursor++;
            while (is_name_char(*cursor)) ++cursor;
            token.kind = T_YTD_OP; token.text = copy_range(start, (size_t)(cursor - start));
            add_token(parser, token); continue;
        }
        if (is_name_start(*cursor)) {
            const char *start = cursor++;
            while (is_name_char(*cursor)) ++cursor;
            token.kind = T_NAME; token.text = copy_range(start, (size_t)(cursor - start));
            add_token(parser, token); continue;
        }
        if (isdigit((unsigned char)*cursor) || (*cursor == '.' && isdigit((unsigned char)cursor[1]))) {
            char *end = NULL;
            errno = 0;
            token.number = strtod(cursor, &end);
            if (errno == ERANGE || end == cursor) { report_error(line, "invalid number");
                    while (*cursor && *cursor != '\n') ++cursor;
                    continue; }
            token.kind = T_NUMBER; token.text = copy_range(cursor, (size_t)(end - cursor));
            cursor = end; add_token(parser, token); continue;
        }
        if (*cursor == '"' || *cursor == '\'') {
            char quote = *cursor++;
            size_t capacity = 32, length = 0;
            char *value = malloc(capacity);
            if (!value) { fputs("out of memory\n", stderr); exit(2); }
            while (*cursor && *cursor != quote) {
                char ch = *cursor++;
                if (ch == '\\' && *cursor) {
                    ch = *cursor++;
                    if (ch == 'n') ch = '\n'; else if (ch == 't') ch = '\t';
                } else if (ch == '\n') ++line;
                if (length + 1 >= capacity) { capacity *= 2; value = realloc(value, capacity); }
                value[length++] = ch;
            }
            if (*cursor != quote) { free(value); report_error(line, "unterminated string");
                    while (*cursor && *cursor != '\n') ++cursor;
                    continue; }
            ++cursor; value[length] = '\0'; token.kind = T_STRING; token.text = value;
            add_token(parser, token); continue;
        }
        ++cursor;
        switch (cursor[-1]) {
            case '(': token.kind = T_LPAREN; break; case ')': token.kind = T_RPAREN; break;
            case '{': token.kind = T_LBRACE; break; case '}': token.kind = T_RBRACE; break;
            case ',': token.kind = T_COMMA; break; case ';': token.kind = T_SEMI; break;
            case '+': token.kind = T_PLUS; break; case '-': token.kind = T_MINUS; break;
            case '|': if (*cursor == '|') { ++cursor; token.kind = T_STREAM; } else { report_error(line, "expected '||' stream operator"); continue; } break;
            case '*': if (*cursor == '*') { ++cursor; token.kind = T_POWER; } else token.kind = T_STAR; break;
            case '/': if (*cursor == '/') { ++cursor; token.kind = T_IDIV; } else token.kind = T_SLASH; break;
            case '.': if (*cursor == '.') { ++cursor; token.kind = T_CONCAT; } else token.kind = T_DOT; break;
            case '%': token.kind = T_PERCENT; break;
            case '=': if (*cursor == '=') { ++cursor; token.kind = T_EQ; } else token.kind = T_ASSIGN; break;
                case '~': if (*cursor == '=') { ++cursor; token.kind = T_NE; } else { report_error(line, "expected ~="); continue; } break;
            case '<':
                if (*cursor == '^') { ++cursor; token.kind = T_ERROR_OUTPUT; }
                else if (*cursor == '=') { ++cursor; token.kind = T_LE; }
                else token.kind = T_LT;
                break;
            case '>':
                if (*cursor == '^') { ++cursor; token.kind = T_OUTPUT; }
                else if (*cursor == '=') { ++cursor; token.kind = T_GE; }
                else token.kind = T_GT;
                break;
            default: report_error(line, "unexpected character"); continue;
        }
        add_token(parser, token);
    }
    collecting_tokens = false;
    add_token(parser, (Token){ .kind = T_EOF, .line = line });
    if (diagnostic_count != diagnostics_before) failed = true;
}

static Token *peek(Parser *p) { return &p->items[p->at]; }
static Token *previous(Parser *p) { return &p->items[p->at - 1]; }
static bool keyword(Parser *p, const char *name) { return peek(p)->kind == T_NAME && strcmp(peek(p)->text, name) == 0; }
static bool match(Parser *p, TokenKind kind) { if (peek(p)->kind != kind) return false; ++p->at; return true; }
static bool match_keyword(Parser *p, const char *name) { if (!keyword(p, name)) return false; ++p->at; return true; }

static bool expect(Parser *p, TokenKind kind, const char *message) {
    if (match(p, kind)) return true;
    report_error(peek(p)->line, message); return false;
}

static bool expect_keyword(Parser *p, const char *name) {
    if (match_keyword(p, name)) return true;
    report_error(peek(p)->line, "unexpected keyword or missing block delimiter"); return false;
}

static Expr *new_expr(ExprKind kind, int line) {
    Expr *expr = calloc(1, sizeof(*expr));
    if (!expr) { fputs("out of memory\n", stderr); exit(2); }
    expr->kind = kind; expr->line = line; return expr;
}

static Stmt *new_stmt(StmtKind kind, int line) {
    Stmt *stmt = calloc(1, sizeof(*stmt));
    if (!stmt) { fputs("out of memory\n", stderr); exit(2); }
    stmt->kind = kind; stmt->line = line; return stmt;
}

static Expr *parse_expression(Parser *p, int minimum);

static Expr *parse_primary(Parser *p) {
    Token token = *peek(p);
    if (match(p, T_NUMBER)) { Expr *e = new_expr(E_VALUE, token.line); e->as.value.kind = V_NUMBER; e->as.value.as.number = token.number; return e; }
    if (match(p, T_STRING)) { Expr *e = new_expr(E_VALUE, token.line); e->as.value.kind = V_STRING; e->as.value.as.string = token.text; return e; }
    if (match(p, T_CUSTOM) || match(p, T_NAME)) {
        bool custom = previous(p)->kind == T_CUSTOM;
        char *name = previous(p)->text;
        if (!custom && strcmp(name, "yes") == 0) { Expr *e = new_expr(E_VALUE, token.line); e->as.value.kind = V_BOOL; e->as.value.as.boolean = true; return e; }
        if (!custom && strcmp(name, "no") == 0) { Expr *e = new_expr(E_VALUE, token.line); e->as.value.kind = V_BOOL; e->as.value.as.boolean = false; return e; }
        if (!custom && strcmp(name, "void") == 0) { Expr *e = new_expr(E_VALUE, token.line); e->as.value.kind = V_NIL; return e; }
        Expr *e = new_expr(E_VARIABLE, token.line); e->column = token.column; e->as.name = name; return e;
    }
    if (match(p, T_LPAREN)) {
        Expr *e = parse_expression(p, 1);
        expect(p, T_RPAREN, "expected ')' after expression");
        return e;
    }
    report_error(token.line, "expected an expression");
    return new_expr(E_VALUE, token.line);
}

static Expr *parse_prefix(Parser *p) {
    if (match(p, T_MINUS) || match_keyword(p, "invert")) {
        Token *op = previous(p);
        Expr *e = new_expr(E_UNARY, op->line);
        e->as.unary.op = op->kind == T_MINUS ? "-" : "invert";
        e->as.unary.right = parse_expression(p, 7);
        return e;
    }
    Expr *expr = parse_primary(p);
    for (;;) {
      if (match(p, T_DOT)) {
        Token member = *peek(p);
        if (!expect(p, T_NAME, "expected a member name after '.'")) break;
        Expr *access = new_expr(E_MEMBER, member.line);
        access->as.member.object = expr;
        access->as.member.name = member.text;
        expr = access;
        continue;
      }
      if (match(p, T_LPAREN)) {
        Expr *call = new_expr(E_CALL, expr->line);
        call->as.call.callee = expr;
        if (!match(p, T_RPAREN)) {
            do {
                Expr *arg = parse_expression(p, 1);
                call->as.call.args = realloc(call->as.call.args, (call->as.call.count + 1) * sizeof(*call->as.call.args));
                call->as.call.args[call->as.call.count++] = arg;
            } while (match(p, T_COMMA));
            expect(p, T_RPAREN, "expected ')' after arguments");
        }
        expr = call;
        continue;
      }
      break;
    }
    return expr;
}

static int precedence(Parser *p, const char **op) {
    TokenKind kind = peek(p)->kind;
    if (kind == T_NAME && strcmp(peek(p)->text, "define") == 0 &&
        p->at + 1 < p->count && p->items[p->at + 1].kind == T_ASSIGN) {
        *op = "define=";
        return 3;
    }
    if (kind == T_NAME && (strcmp(peek(p)->text, "either") == 0 || strcmp(peek(p)->text, "both") == 0)) {
        *op = peek(p)->text; return strcmp(*op, "either") == 0 ? 1 : 2;
    }
    switch (kind) {
        case T_EQ: *op = "=="; return 3; case T_NE: *op = "~="; return 3;
        case T_LT: *op = "<"; return 3; case T_LE: *op = "<="; return 3;
        case T_GT: *op = ">"; return 3; case T_GE: *op = ">="; return 3;
        case T_PLUS: *op = "+"; return 4; case T_MINUS: *op = "-"; return 4;
        case T_CONCAT: *op = ".."; return 4;
        case T_STAR: *op = "*"; return 5; case T_SLASH: *op = "/"; return 5;
        case T_IDIV: *op = "//"; return 5; case T_PERCENT: *op = "%"; return 5;
        case T_POWER: *op = "**"; return 6; default: return 0;
    }
}

static Expr *parse_expression(Parser *p, int minimum) {
    Expr *left = parse_prefix(p);
    while (!failed) {
        const char *op = NULL;
        int level = precedence(p, &op);
        if (level < minimum || level == 0) break;
        if (strcmp(op, "define=") == 0) p->at += 2;
        else ++p->at;
        Expr *right = parse_expression(p, strcmp(op, "**") == 0 ? level : level + 1);
        Expr *binary = new_expr(E_BINARY, left->line);
        binary->as.binary.op = (char *)op;
        binary->as.binary.left = left;
        binary->as.binary.right = right;
        left = binary;
    }
    return left;
}

static Stmt *parse_block(Parser *p, bool stop_at_else, bool stop_at_brace) {
    ++p->block_depth;
    Stmt *head = NULL, **tail = &head;
    while (peek(p)->kind != T_EOF && (!p->legacy_source || !keyword(p, "done")) &&
           !(stop_at_else && keyword(p, "else")) && !(stop_at_brace && peek(p)->kind == T_RBRACE)) {
        if (!p->legacy_source && (keyword(p, "done") || keyword(p, "doit") || keyword(p, "execute"))) {
            report_error_at(peek(p)->line, peek(p)->column, "legacy block keywords are not valid in modern Y++; use '{' and '}'");
            ++p->at;
            continue;
        }
        if (match(p, T_SEMI)) continue;
        size_t before = p->at;
        Stmt *stmt = NULL;
        Token start = *peek(p);
        if (match_keyword(p, "stash") || match_keyword(p, "num") || match_keyword(p, "dec")) {
            const char *declaration_type = previous(p)->text;
            if (!match(p, T_NAME) && !match(p, T_CUSTOM)) {
                char message[96];
                snprintf(message, sizeof(message), "expected a variable name after %s", declaration_type);
                report_error(peek(p)->line, message);
            } else {
                Token name = *previous(p);
                stmt = new_stmt(S_LOCAL, start.line); stmt->as.variable.name = name.text;
                if (match(p, T_ASSIGN)) stmt->as.variable.value = parse_expression(p, 1);
            }
        } else if (match_keyword(p, "dodef") || match_keyword(p, "funemp") || match_keyword(p, "define")) {
            const char *declaration_kind = previous(p)->text;
            bool is_dodef = strcmp(declaration_kind, "dodef") == 0;
            bool is_funemp = strcmp(declaration_kind, "funemp") == 0;
            if ((is_dodef || is_funemp) && (p->block_depth != 1 || p->class_depth != 0))
                report_error(start.line, "dodef and funemp declarations are only allowed at the program's top level");
            if (!is_dodef && !is_funemp && p->dodef_depth == 0 && p->funemp_depth == 0 && p->class_depth == 0 && !p->header_library && !p->legacy_source)
                report_error_at(start.line, start.column, "define is only allowed inside a dodef or funemp function, a class body, or a .hlypp header library");
            Token name = *peek(p);
            if (!expect(p, T_NAME, "expected a procedure name")) {
                stmt = NULL;
            } else {
                stmt = new_stmt(S_FUNCTION, start.line); stmt->as.function.name = name.text;
                stmt->as.function.dodef = is_dodef; stmt->as.function.funemp = is_funemp;
                expect(p, T_LPAREN, "expected '(' after procedure name");
                if (!match(p, T_RPAREN)) {
                    do {
                        Token param = *peek(p);
                        if (!expect(p, T_NAME, "expected a parameter name")) break;
                        stmt->as.function.params = realloc(stmt->as.function.params, (stmt->as.function.count + 1) * sizeof(char *));
                        stmt->as.function.params[stmt->as.function.count++] = param.text;
                    } while (match(p, T_COMMA));
                    expect(p, T_RPAREN, "expected ')' after parameters");
                }
                ++p->function_depth;
                if (is_dodef) ++p->dodef_depth;
                if (is_funemp) ++p->funemp_depth;
                bool enclosing_funemp = p->current_function_funemp;
                p->current_function_funemp = is_funemp;
                if (match(p, T_LBRACE)) {
                    stmt->as.function.body = parse_block(p, false, true);
                    expect(p, T_RBRACE, "expected '}' after function body");
                    /* Function declaration braces do not require a trailing semicolon. */
                } else if (p->legacy_source) {
                    stmt->as.function.body = parse_block(p, false, false);
                    expect_keyword(p, "done");
                } else {
                    report_error_at(start.line, start.column, "expected '{' before function body; modern Y++ functions require braces");
                    while (peek(p)->kind != T_EOF) ++p->at;
                }
                p->current_function_funemp = enclosing_funemp;
                --p->function_depth;
                if (is_dodef) --p->dodef_depth;
                if (is_funemp) --p->funemp_depth;
            }
        } else if (match_keyword(p, "class")) {
            Token name = *peek(p);
            if (!expect(p, T_NAME, "expected a class name")) { stmt = NULL; }
            else {
                stmt = new_stmt(S_CLASS, start.line);
                stmt->as.class_decl.name = name.text;
                if (match_keyword(p, "extends")) {
                    Token parent = *peek(p);
                    if (expect(p, T_NAME, "expected a parent class name after extends")) stmt->as.class_decl.parent_name = parent.text;
                }
                expect(p, T_LBRACE, "expected '{' before class body");
                ++p->class_depth;
                stmt->as.class_decl.body = parse_block(p, false, true);
                --p->class_depth;
                expect(p, T_RBRACE, "expected '}' after class body");
                if (!p->legacy_source) expect(p, T_SEMI, "expected ';' after class body");
            }
        } else if (match_keyword(p, "when")) {
            stmt = new_stmt(S_IF, start.line);
            stmt->as.conditional.condition = parse_expression(p, 1);
            if (match(p, T_LBRACE)) {
                stmt->as.conditional.yes = parse_block(p, false, true);
                expect(p, T_RBRACE, "expected '}' after when block");
                if (!p->legacy_source && p->function_depth > 0) expect(p, T_SEMI, "expected ';' after when block inside a function");
                if (match_keyword(p, "else")) {
                    expect(p, T_LBRACE, "expected '{' after else");
                    stmt->as.conditional.no = parse_block(p, false, true);
                    expect(p, T_RBRACE, "expected '}' after else block");
                    if (!p->legacy_source && p->function_depth > 0) expect(p, T_SEMI, "expected ';' after else block inside a function");
                }
            } else if (p->legacy_source) {
                expect_keyword(p, "doit");
                stmt->as.conditional.yes = parse_block(p, true, false);
                if (match_keyword(p, "else")) stmt->as.conditional.no = parse_block(p, false, false);
                expect_keyword(p, "done");
            } else {
                report_error(start.line, "expected '{' after when condition; use braces instead of doit/done");
                while (peek(p)->kind != T_EOF) ++p->at;
            }
        } else if (match_keyword(p, "repeatwhile")) {
            stmt = new_stmt(S_WHILE, start.line);
            stmt->as.loop.condition = parse_expression(p, 1);
            if (match(p, T_LBRACE)) {
                stmt->as.loop.body = parse_block(p, false, true);
                expect(p, T_RBRACE, "expected '}' after repeatwhile block");
                if (!p->legacy_source && p->function_depth > 0) expect(p, T_SEMI, "expected ';' after repeatwhile block inside a function");
            } else if (p->legacy_source) {
                expect_keyword(p, "execute");
                stmt->as.loop.body = parse_block(p, false, false);
                expect_keyword(p, "done");
            } else {
                report_error(start.line, "expected '{' after repeatwhile condition; use braces instead of execute/done");
                while (peek(p)->kind != T_EOF) ++p->at;
            }
        } else if (match_keyword(p, "lpdo")) {
            stmt = new_stmt(S_LPDO, start.line);
            expect(p, T_LPAREN, "expected '(' after lpdo");
            bool declares_loop_variable = match_keyword(p, "stash") || match_keyword(p, "num") || match_keyword(p, "dec");
            Token init_name = *peek(p);
            if (!expect(p, T_NAME, "expected a loop variable in lpdo initializer")) {
                stmt = NULL;
            } else {
                stmt->as.lpdo.init = new_stmt(declares_loop_variable ? S_LOCAL : S_ASSIGN, start.line);
                stmt->as.lpdo.init->as.variable.name = init_name.text;
                expect(p, T_ASSIGN, "expected '=' in lpdo initializer");
                stmt->as.lpdo.init->as.variable.value = parse_expression(p, 1);
                expect(p, T_SEMI, "expected ';' after lpdo initializer");
                stmt->as.lpdo.condition = parse_expression(p, 1);
                expect(p, T_SEMI, "expected ';' after lpdo condition");
                Token update_name = *peek(p);
                if (expect(p, T_NAME, "expected a loop variable in lpdo update")) {
                    stmt->as.lpdo.update = new_stmt(S_ASSIGN, start.line);
                    stmt->as.lpdo.update->as.variable.name = update_name.text;
                    expect(p, T_ASSIGN, "expected '=' in lpdo update");
                    stmt->as.lpdo.update->as.variable.value = parse_expression(p, 1);
                }
                expect(p, T_RPAREN, "expected ')' after lpdo clauses");
                if (match(p, T_LBRACE)) {
                    stmt->as.lpdo.body = parse_block(p, false, true);
                    expect(p, T_RBRACE, "expected '}' after lpdo block");
                    if (!p->legacy_source && p->function_depth > 0)
                        expect(p, T_SEMI, "expected ';' after lpdo block inside a function");
                } else {
                    report_error(start.line, "expected '{' after lpdo clauses");
                }
            }
        } else if (match_keyword(p, "stat")) {
            stmt = new_stmt(S_STATUS, start.line);
            stmt->as.expression = parse_expression(p, 1);
        } else if ((peek(p)->kind == T_YTD_OP &&
                    (strcmp(peek(p)->text, "yout") == 0 || strcmp(peek(p)->text, "yerr") == 0)) || keyword(p, "yout")) {
            bool namespaced = peek(p)->kind == T_YTD_OP;
            bool error_stream = namespaced && strcmp(peek(p)->text, "yerr") == 0;
            if (namespaced) ++p->at; else match_keyword(p, "yout");
            stmt = new_stmt(error_stream ? S_STREAM_ERROR : S_STREAM_OUTPUT, start.line);
            expect(p, T_STREAM, "expected || after Y++ stream operation");
            for (;;) {
                Expr *part = parse_expression(p, 1);
                stmt->as.stream_output.values = realloc(stmt->as.stream_output.values,
                    (stmt->as.stream_output.count + 1) * sizeof(Expr *));
                stmt->as.stream_output.values[stmt->as.stream_output.count++] = part;
                if (!match(p, T_STREAM)) {
                    if (peek(p)->kind == T_SEMI || peek(p)->kind == T_EOF || peek(p)->line > start.line) break;
                    report_error(start.line, "expected || after stream value");
                    break;
                }
                if (match_keyword(p, "finl")) { stmt->as.stream_output.newline = true; break; }
                if (peek(p)->kind == T_SEMI || peek(p)->kind == T_EOF || peek(p)->line > start.line) break;
            }
        } else if (peek(p)->kind == T_YTD_OP && strcmp(peek(p)->text, "filsv") == 0) {
            ++p->at;
            stmt = new_stmt(S_FILE_SAVE, start.line);
            expect(p, T_STREAM, "expected || after ytd::filsv");
            if (match(p, T_STRING)) stmt->as.file_save.path = previous(p)->text;
            else if (match(p, T_NAME)) {
                Token path = *previous(p);
                char *buffer = malloc(strlen(path.text) + 256);
                if (!buffer) { fputs("out of memory\n", stderr); exit(2); }
                strcpy(buffer, path.text);
                while (match(p, T_DOT)) {
                    Token part = *peek(p);
                    if (!expect(p, T_NAME, "expected filename extension after '.'")) break;
                    strcat(buffer, "."); strcat(buffer, part.text);
                }
                stmt->as.file_save.path = buffer;
            } else report_error(peek(p)->line, "expected a filename after ytd::filsv ||");
            if (match(p, T_STREAM)) {
                stmt->as.file_save.has_contents = true;
                stmt->as.file_save.contents = parse_expression(p, 1);
            }
        } else if (peek(p)->kind == T_YTD_OP && strcmp(peek(p)->text, "timeo") == 0) {
            ++p->at;
            stmt = new_stmt(S_TIMEO, start.line);
            expect(p, T_STREAM, "expected || after ytd::timeo");
            stmt->as.expression = parse_expression(p, 1);
        } else if (match_keyword(p, "lineread")) {
            stmt = new_stmt(S_STREAM_INPUT, start.line);
            expect(p, T_LPAREN, "expected '(' after lineread");
            if (peek(p)->kind == T_YTD_OP && strcmp(peek(p)->text, "yin") == 0) ++p->at;
            else if (!match_keyword(p, "yin")) report_error(peek(p)->line, "expected yin inside lineread");
            expect(p, T_STREAM, "expected || after yin in lineread");
            Expr *first = parse_expression(p, 1);
            if (first && first->kind == E_VARIABLE) {
                stmt->as.stream_input.name = first->as.name;
            } else {
                stmt->as.stream_input.prompt = first;
                expect(p, T_STREAM, "expected || after lineread prompt");
                Expr *target = parse_expression(p, 1);
                if (!target || target->kind != E_VARIABLE)
                    report_error(start.line, "lineread expects a variable after its prompt");
                else stmt->as.stream_input.name = target->as.name;
            }
            expect(p, T_SEMI, "expected ';' after yin operation inside lineread");
            expect(p, T_RPAREN, "expected ')' after lineread input operation");
        } else if ((peek(p)->kind == T_YTD_OP && strcmp(peek(p)->text, "yin") == 0) || keyword(p, "yin")) {
            if (peek(p)->kind == T_YTD_OP) ++p->at; else match_keyword(p, "yin");
            stmt = new_stmt(S_STREAM_INPUT, start.line);
            expect(p, T_STREAM, "expected || after yin");
            Expr *first = parse_expression(p, 1);
            expect(p, T_STREAM, "expected || after yin input target or prompt");
            if (first && first->kind == E_VARIABLE) {
                stmt->as.stream_input.name = first->as.name;
            } else {
                stmt->as.stream_input.prompt = first;
                Expr *target = parse_expression(p, 1);
                if (!target || target->kind != E_VARIABLE) report_error(start.line, "yin expects a variable after its prompt");
                else stmt->as.stream_input.name = target->as.name;
                expect(p, T_STREAM, "expected || after yin target variable");
            }
        } else if (match(p, T_ENTRYUSE)) {
            stmt = new_stmt(S_ENTRYUSE, start.line);
            stmt->as.directive_path = previous(p)->text;
        } else if (match_keyword(p, "defer")) {
            stmt = new_stmt(S_DEFER, start.line);
            if (p->function_depth == 0)
                report_error_at(start.line, start.column, "defer is only valid inside a function or class method");
            stmt->as.expression = parse_expression(p, 1);
        } else if (match_keyword(p, "give")) {
            stmt = new_stmt(S_RETURN, start.line);
            if (peek(p)->kind != T_SEMI && peek(p)->kind != T_RBRACE &&
                !(p->legacy_source && keyword(p, "done")) && peek(p)->kind != T_EOF) {
                if (p->current_function_funemp)
                    report_error(start.line, "funemp functions cannot return a value; use 'give;' to return early");
                stmt->as.returned.value = parse_expression(p, 1);
            }
        } else if (match_keyword(p, "escape")) {
            stmt = new_stmt(S_BREAK, start.line);
        } else if (match_keyword(p, "writescrn")) {
            stmt = new_stmt(S_OUTPUT, start.line);
            expect(p, T_OUTPUT, "expected >^ after writescrn");
            stmt->as.expression = parse_expression(p, 1);
        } else if (match_keyword(p, "errstate")) {
            stmt = new_stmt(S_ERROR_OUTPUT, start.line);
            expect(p, T_ERROR_OUTPUT, "expected <^ after errstate");
            stmt->as.expression = parse_expression(p, 1);
        } else if (match_keyword(p, "memdesig")) {
            Token name = *peek(p);
            if (!match(p, T_CUSTOM) && !match(p, T_NAME)) report_error(peek(p)->line, "expected a variable name after memdesig");
            else name = *previous(p);
            stmt = new_stmt(S_MEMORY, start.line); stmt->as.memory.name = name.text;
            if (!match(p, T_COMMA) && !match(p, T_ASSIGN)) report_error(peek(p)->line, "expected ',' before memory size");
            stmt->as.memory.size = parse_expression(p, 1);
        } else if (match(p, T_LIBINC)) {
            stmt = new_stmt(S_INCLUDE, start.line);
            stmt->as.expression = parse_expression(p, 1);
        } else if (match(p, T_EMBEDDED_LIBRARY)) {
            stmt = new_stmt(S_EMBEDDED_INCLUDE, start.line);
            stmt->as.embedded_library = previous(p)->text;
        } else if (match(p, T_ADEQUIT)) {
            stmt = new_stmt(S_ADEQUIT, start.line);
            stmt->as.expression = new_expr(E_VALUE, start.line);
            stmt->as.expression->as.value.kind = V_STRING;
            stmt->as.expression->as.value.as.string = previous(p)->text;
        } else if (match(p, T_YENABLE)) {
            stmt = new_stmt(S_YENABLE, start.line); stmt->as.directive_path = previous(p)->text;
        } else if (match(p, T_YIMPORT)) {
            stmt = new_stmt(S_YIMPORT, start.line); stmt->as.directive_path = previous(p)->text;
        } else if (peek(p)->kind == T_CUSTOM || peek(p)->kind == T_NAME) {
            Token name = *peek(p); ++p->at;
            if (match(p, T_DOT)) {
                Token member = *peek(p);
                if (!expect(p, T_NAME, "expected a member name after '.'")) { stmt = NULL; }
                else if (match(p, T_ASSIGN)) {
                    stmt = new_stmt(S_MEMBER_ASSIGN, start.line);
                    stmt->as.member_assignment.object = new_expr(E_VARIABLE, name.line);
                    stmt->as.member_assignment.object->column = name.column;
                    stmt->as.member_assignment.object->as.name = name.text;
                    stmt->as.member_assignment.name = member.text;
                    stmt->as.member_assignment.value = parse_expression(p, 1);
                } else { p->at = before; stmt = new_stmt(S_EXPR, start.line); stmt->as.expression = parse_expression(p, 1); }
            } else if (match(p, T_ASSIGN)) {
                stmt = new_stmt(S_ASSIGN, start.line); stmt->as.variable.name = name.text;
                stmt->as.variable.value = parse_expression(p, 1);
            } else {
                --p->at;
                stmt = new_stmt(S_EXPR, start.line); stmt->as.expression = parse_expression(p, 1);
            }
        } else {
            report_error(peek(p)->line, "unexpected token at start of statement");
        }
        if (stmt) { stmt->column = start.column; *tail = stmt; tail = &stmt->next; }
        if (failed) {
            failed = false;
            if (last_error_line == start.line) {
                while (peek(p)->kind != T_EOF && peek(p)->line <= start.line &&
                       !(p->legacy_source && keyword(p, "done")) && !(stop_at_else && keyword(p, "else")) && !(stop_at_brace && peek(p)->kind == T_RBRACE)) ++p->at;
            }
            if (p->at == before && peek(p)->kind != T_EOF &&
                !(p->legacy_source && keyword(p, "done")) &&
                !(stop_at_else && keyword(p, "else")) && !(stop_at_brace && peek(p)->kind == T_RBRACE)) ++p->at;
            continue;
        }
        match(p, T_SEMI);
        if (p->at == before) {
            report_error(peek(p)->line, "parser made no progress");
            failed = false;
            if (peek(p)->kind != T_EOF && !keyword(p, "done") &&
                !(stop_at_else && keyword(p, "else"))) ++p->at;
        }
    }
    --p->block_depth;
    return head;
}

static Env *new_env(Env *parent) { Env *env = calloc(1, sizeof(*env)); if (!env) exit(2); env->parent = parent; return env; }

static Value nil_value(void) { return (Value){ .kind = V_NIL }; }

static Value *find_value(Env *env, const char *name) {
    for (Env *scope = env; scope; scope = scope->parent)
        for (size_t i = 0; i < scope->count; ++i)
            if (strcmp(scope->names[i], name) == 0) return &scope->values[i];
    return NULL;
}

static Value *find_local_value(Env *env, const char *name) {
    if (!env) return NULL;
    for (size_t i = 0; i < env->count; ++i)
        if (strcmp(env->names[i], name) == 0) return &env->values[i];
    return NULL;
}

static void define_value(Env *env, const char *name, Value value) {
    for (size_t i = 0; i < env->count; ++i) if (strcmp(env->names[i], name) == 0) { env->values[i] = value; return; }
    if (env->count == env->capacity) {
        env->capacity = env->capacity ? env->capacity * 2 : 8;
        env->names = realloc(env->names, env->capacity * sizeof(char *));
        env->values = realloc(env->values, env->capacity * sizeof(Value));
    }
    env->names[env->count] = (char *)name; env->values[env->count++] = value;
}

static bool truthy(Value value) { return value.kind != V_NIL && !(value.kind == V_BOOL && !value.as.boolean); }

static void write_value(FILE *out, Value value) {
    switch (value.kind) {
        case V_NIL: fputs("void", out); break;
        case V_NUMBER: if (value.as.number == floor(value.as.number)) fprintf(out, "%.0f", value.as.number); else fprintf(out, "%.15g", value.as.number); break;
        case V_STRING: fputs(value.as.string, out); break;
        case V_BOOL: fputs(value.as.boolean ? "yes" : "no", out); break;
        case V_FUNCTION: fputs("<function>", out); break;
        case V_MEMORY: fprintf(out, "<memory:%zu>", value.as.memory->size); break;
        case V_CLASS: fprintf(out, "<class:%s>", value.as.class_type->name); break;
        case V_OBJECT: fprintf(out, "<%s object>", value.as.object->class_type->name); break;
    }
}

typedef struct { bool returned, broke; Value value; } Result;
static Value evaluate(Expr *expr, Env *env);
static Result execute(Stmt *stmt, Env *env);
static Result execute_list(Stmt *stmt, Env *env);
static bool run_source(const char *source, const char *path, Env *env);

static bool number_value(Value value, double *out, int line) {
    if (value.kind != V_NUMBER) { report_error(line, "expected a number"); return false; }
    *out = value.as.number; return true;
}

static Value read_input_line(int line) {
    size_t capacity = 64, length = 0;
    char *buffer = malloc(capacity);
    if (!buffer) { fputs("out of memory\n", stderr); exit(2); }
    int character;
    while ((character = getchar()) != EOF && character != '\n') {
        if (length + 1 >= capacity) {
            capacity *= 2;
            char *grown = realloc(buffer, capacity);
            if (!grown) { free(buffer); fputs("out of memory\n", stderr); exit(2); }
            buffer = grown;
        }
        buffer[length++] = (char)character;
    }
    if (character == EOF && ferror(stdin)) {
        free(buffer);
        report_error(line, "failed to read input");
        return nil_value();
    }
    if (character == EOF && length == 0) { free(buffer); return nil_value(); }
    if (length > 0 && buffer[length - 1] == '\r') --length;
    buffer[length] = '\0';
    return (Value){ .kind = V_STRING, .as.string = buffer };
}

static bool initialize_class(Class *class_type, Env *fields, Env *lookup, int line) {
    if (class_type->parent_name) {
        Value parent = nil_value();
        Value *found = find_value(lookup, class_type->parent_name);
        if (!found || found->kind != V_CLASS) {
            report_error(line, "parent class is undefined or is not a class");
            return false;
        }
        parent = *found;
        if (!initialize_class(parent.as.class_type, fields, lookup, line)) return false;
    }
    Result result = execute_list(class_type->body, fields);
    return !failed && !result.returned && !result.broke;
}

static void run_deferred(Env *env) {
    while (env && env->deferred_count > 0) {
        Expr *expression = env->deferred[--env->deferred_count];
        bool previous_failure = failed;
        failed = false;
        (void)evaluate(expression, env);
        bool cleanup_failure = failed;
        failed = previous_failure || cleanup_failure;
    }
    if (env) {
        free(env->deferred);
        env->deferred = NULL;
        env->deferred_capacity = 0;
    }
}

static Value call_function(Expr *expr, Env *env) {
    bool builtin = false;
    if (expr->as.call.callee->kind == E_VARIABLE) {
        const char *name = expr->as.call.callee->as.name;
        builtin = find_native(name) != NULL || strcmp(name, "memread") == 0 || strcmp(name, "memwrite") == 0 || strcmp(name, "tostring") == 0 || strcmp(name, "input") == 0 || strcmp(name, "type") == 0 || strcmp(name, "tonumber") == 0 || strcmp(name, "length") == 0 || strcmp(name, "abs") == 0 || strcmp(name, "sqrt") == 0 || strcmp(name, "floor") == 0 || strcmp(name, "ceil") == 0 || strcmp(name, "round") == 0 || strcmp(name, "pow") == 0 || strcmp(name, "min") == 0 || strcmp(name, "max") == 0 || strcmp(name, "sin") == 0 || strcmp(name, "cos") == 0 || strcmp(name, "tan") == 0 || strcmp(name, "log") == 0 || strcmp(name, "exp") == 0 || strcmp(name, "sign") == 0 || strcmp(name, "isnumber") == 0 || strcmp(name, "isstring") == 0 || strcmp(name, "isboolean") == 0 || strcmp(name, "isvoid") == 0 || strcmp(name, "upper") == 0 || strcmp(name, "lower") == 0 || strcmp(name, "contains") == 0 || strcmp(name, "startswith") == 0 || strcmp(name, "endswith") == 0 || strcmp(name, "substring") == 0 || strcmp(name, "replace") == 0 || strcmp(name, "repeat") == 0 || strcmp(name, "reverse") == 0 || strcmp(name, "charat") == 0 || strcmp(name, "isfinite") == 0 || strcmp(name, "isnan") == 0 || strcmp(name, "hypot") == 0 || strcmp(name, "atan2") == 0 || strcmp(name, "radians") == 0 || strcmp(name, "degrees") == 0 || strcmp(name, "sum") == 0 || strcmp(name, "average") == 0 || strcmp(name, "clamp") == 0 || strcmp(name, "lerp") == 0;
    }
    Value callee = builtin ? nil_value() : evaluate(expr->as.call.callee, env);
    Value *args = expr->as.call.count ? calloc(expr->as.call.count, sizeof(Value)) : NULL;
    for (size_t i = 0; i < expr->as.call.count; ++i) args[i] = evaluate(expr->as.call.args[i], env);
    if (callee.kind == V_CLASS) {
        Object *object = calloc(1, sizeof(*object));
        if (!object) { fputs("out of memory\\n", stderr); exit(2); }
        object->class_type = callee.as.class_type;
        object->fields = new_env(object->class_type->closure);
        Value instance = { .kind = V_OBJECT, .as.object = object };
        define_value(object->fields, "this", instance);
        if (!initialize_class(object->class_type, object->fields, env, expr->line)) { free(args); return nil_value(); }
        Value *constructor = find_local_value(object->fields, "init");
        if (constructor && constructor->kind == V_FUNCTION) {
            Function *function = constructor->as.function;
            Env *call_env = new_env(function->closure);
            for (size_t i = 0; i < function->param_count; ++i)
                define_value(call_env, function->params[i], i < expr->as.call.count ? args[i] : nil_value());
            (void)execute_list(function->body, call_env);
            run_deferred(call_env);
        } else if (expr->as.call.count != 0) {
            report_error(expr->line, "class has no init constructor but arguments were supplied");
        }
        free(args);
        return failed ? nil_value() : instance;
    }
    if (callee.kind == V_FUNCTION) {
        Function *function = callee.as.function;
        Env *call_env = new_env(function->closure);
        for (size_t i = 0; i < function->param_count; ++i)
            define_value(call_env, function->params[i], i < expr->as.call.count ? args[i] : nil_value());
        Result result = execute_list(function->body, call_env);
        run_deferred(call_env);
        free(args);
        return result.returned ? result.value : nil_value();
    }
    if (expr->as.call.callee->kind == E_VARIABLE) {
        const char *name = expr->as.call.callee->as.name;
        if (strcmp(name, "input") == 0) {
            if (expr->as.call.count > 1) report_error(expr->line, "input expects zero arguments or one prompt string");
            else if (expr->as.call.count == 1 && args[0].kind != V_STRING) report_error(expr->line, "input prompt must be a string");
            else {
                if (expr->as.call.count == 1) {
                    fputs(args[0].as.string, stdout);
                    fflush(stdout);
                }
                Value result = read_input_line(expr->line);
                free(args);
                return result;
            }
        } else if ((strcmp(name, "isnumber") == 0 || strcmp(name, "isstring") == 0 ||
                    strcmp(name, "isboolean") == 0 || strcmp(name, "isvoid") == 0) && expr->as.call.count == 1) {
            bool matches = strcmp(name, "isnumber") == 0 ? args[0].kind == V_NUMBER :
                           strcmp(name, "isstring") == 0 ? args[0].kind == V_STRING :
                           strcmp(name, "isboolean") == 0 ? args[0].kind == V_BOOL : args[0].kind == V_NIL;
            Value result = { .kind = V_BOOL, .as.boolean = matches };
            free(args); return result;
        } else if ((strcmp(name, "upper") == 0 || strcmp(name, "lower") == 0) && expr->as.call.count == 1) {
            if (args[0].kind != V_STRING) report_error(expr->line, "upper/lower expects a string");
            else {
                size_t n = strlen(args[0].as.string);
                char *converted = copy_range(args[0].as.string, n);
                for (size_t i = 0; i < n; ++i)
                    converted[i] = (char)(strcmp(name, "upper") == 0 ?
                        toupper((unsigned char)converted[i]) : tolower((unsigned char)converted[i]));
                Value result = { .kind = V_STRING, .as.string = converted };
                free(args); return result;
            }
        } else if ((strcmp(name, "contains") == 0 || strcmp(name, "startswith") == 0 || strcmp(name, "endswith") == 0) && expr->as.call.count == 2) {
            if (args[0].kind != V_STRING || args[1].kind != V_STRING) report_error(expr->line, "string predicates expect two strings");
            else {
                const char *source = args[0].as.string, *part = args[1].as.string;
                size_t source_length = strlen(source), part_length = strlen(part);
                bool matches = strcmp(name, "contains") == 0 ? strstr(source, part) != NULL :
                               strcmp(name, "startswith") == 0 ? part_length <= source_length && strncmp(source, part, part_length) == 0 :
                               part_length <= source_length && strcmp(source + source_length - part_length, part) == 0;
                Value result = { .kind = V_BOOL, .as.boolean = matches };
                free(args); return result;
            }
        } else if (strcmp(name, "substring") == 0 && (expr->as.call.count == 2 || expr->as.call.count == 3)) {
            double start_number, count_number = -1;
            if (args[0].kind != V_STRING || !number_value(args[1], &start_number, expr->line) ||
                (expr->as.call.count == 3 && !number_value(args[2], &count_number, expr->line))) {
                if (args[0].kind != V_STRING) report_error(expr->line, "substring expects a string and numeric indexes");
            } else {
                size_t source_length = strlen(args[0].as.string);
                if (floor(start_number) != start_number || start_number < -(double)source_length || start_number > (double)source_length ||
                    (expr->as.call.count == 3 && (floor(count_number) != count_number || count_number < 0))) {
                    report_error(expr->line, "substring indexes must be whole numbers within the string");
                } else {
                    long start = (long)start_number;
                    if (start < 0) start += (long)source_length;
                    size_t available = source_length - (size_t)start;
                    size_t count = expr->as.call.count == 3 && count_number < (double)available ? (size_t)count_number : available;
                    Value result = { .kind = V_STRING, .as.string = copy_range(args[0].as.string + start, count) };
                    free(args); return result;
                }
            }
        } else if (strcmp(name, "charat") == 0 && expr->as.call.count == 2) {
            double index_number;
            if (args[0].kind != V_STRING || !number_value(args[1], &index_number, expr->line)) {
                if (args[0].kind != V_STRING) report_error(expr->line, "charat expects a string and an index");
            } else {
                size_t source_length = strlen(args[0].as.string);
                if (floor(index_number) != index_number || index_number < -(double)source_length || index_number >= (double)source_length) report_error(expr->line, "charat index is outside the string");
                else {
                    long index = (long)index_number;
                    if (index < 0) index += (long)source_length;
                    Value result = { .kind = V_STRING, .as.string = copy_range(args[0].as.string + index, 1) };
                    free(args); return result;
                }
            }
        } else if (strcmp(name, "replace") == 0 && expr->as.call.count == 3) {
            if (args[0].kind != V_STRING || args[1].kind != V_STRING || args[2].kind != V_STRING) report_error(expr->line, "replace expects three strings");
            else {
                const char *source = args[0].as.string, *needle = args[1].as.string, *replacement = args[2].as.string;
                size_t source_length = strlen(source), needle_length = strlen(needle), replacement_length = strlen(replacement), occurrences = 0;
                if (needle_length == 0) report_error(expr->line, "replace search text cannot be empty");
                else if (source_length > 16777216u) report_error(expr->line, "replace source exceeds 16 MiB");
                else {
                    for (const char *scan = source; (scan = strstr(scan, needle)) != NULL; scan += needle_length) ++occurrences;
                    size_t output_length = source_length;
                    if (replacement_length >= needle_length) {
                        size_t growth = replacement_length - needle_length;
                        if (growth && occurrences > (16777216u - source_length) / growth) output_length = 16777217u;
                        else output_length += occurrences * growth;
                    } else output_length -= occurrences * (needle_length - replacement_length);
                    if (output_length > 16777216u) report_error(expr->line, "replace result exceeds 16 MiB");
                    else {
                        char *output = malloc(output_length + 1);
                        if (!output) { fputs("out of memory\n", stderr); exit(2); }
                        const char *scan = source;
                        char *write = output;
                        const char *match;
                        while ((match = strstr(scan, needle)) != NULL) {
                            size_t prefix = (size_t)(match - scan);
                            memcpy(write, scan, prefix); write += prefix;
                            memcpy(write, replacement, replacement_length); write += replacement_length;
                            scan = match + needle_length;
                        }
                        size_t tail = strlen(scan); memcpy(write, scan, tail); write += tail; *write = '\0';
                        Value result = { .kind = V_STRING, .as.string = output };
                        free(args); return result;
                    }
                }
            }
        } else if (strcmp(name, "repeat") == 0 && expr->as.call.count == 2) {
            double count_number;
            if (args[0].kind != V_STRING || !number_value(args[1], &count_number, expr->line)) {
                if (args[0].kind != V_STRING) report_error(expr->line, "repeat expects a string and a count");
            } else {
                size_t source_length = strlen(args[0].as.string);
                if (floor(count_number) != count_number || count_number < 0 || count_number > 1000000 ||
                    (source_length && count_number > 16777216.0 / (double)source_length)) report_error(expr->line, "repeat count or result size is out of range");
                else {
                    size_t count = (size_t)count_number, output_length = source_length * count;
                    char *output = malloc(output_length + 1);
                    if (!output) { fputs("out of memory\n", stderr); exit(2); }
                    for (size_t i = 0; i < count; ++i) memcpy(output + i * source_length, args[0].as.string, source_length);
                    output[output_length] = '\0';
                    Value result = { .kind = V_STRING, .as.string = output };
                    free(args); return result;
                }
            }
        } else if (strcmp(name, "reverse") == 0 && expr->as.call.count == 1) {
            if (args[0].kind != V_STRING) report_error(expr->line, "reverse expects a string");
            else {
                size_t n = strlen(args[0].as.string);
                char *output = copy_range(args[0].as.string, n);
                for (size_t i = 0; i < n / 2; ++i) { char swap = output[i]; output[i] = output[n - i - 1]; output[n - i - 1] = swap; }
                Value result = { .kind = V_STRING, .as.string = output };
                free(args); return result;
            }
        } else if ((strcmp(name, "isfinite") == 0 || strcmp(name, "isnan") == 0) && expr->as.call.count == 1) {
            if (args[0].kind != V_NUMBER) report_error(expr->line, "isfinite/isnan expects a number");
            else {
                Value result = { .kind = V_BOOL, .as.boolean = strcmp(name, "isfinite") == 0 ? isfinite(args[0].as.number) : isnan(args[0].as.number) };
                free(args); return result;
            }
        } else if ((strcmp(name, "sum") == 0 || strcmp(name, "average") == 0) && expr->as.call.count > 0) {
            double total = 0;
            for (size_t i = 0; i < expr->as.call.count; ++i) {
                double number;
                if (!number_value(args[i], &number, expr->line)) { free(args); return nil_value(); }
                total += number;
            }
            if (!isfinite(total)) report_error(expr->line, "sum/average produced a non-finite result");
            else {
                Value result = { .kind = V_NUMBER, .as.number = strcmp(name, "average") == 0 ? total / (double)expr->as.call.count : total };
                free(args); return result;
            }
        } else if (strcmp(name, "clamp") == 0 && expr->as.call.count == 3) {
            double value, low, high;
            if (!number_value(args[0], &value, expr->line) || !number_value(args[1], &low, expr->line) ||
                !number_value(args[2], &high, expr->line)) { free(args); return nil_value(); }
            if (low > high) report_error(expr->line, "clamp lower bound exceeds upper bound");
            else {
                Value result = { .kind = V_NUMBER, .as.number = fmin(fmax(value, low), high) };
                free(args); return result;
            }
        } else if (strcmp(name, "lerp") == 0 && expr->as.call.count == 3) {
            double from, to, amount;
            if (!number_value(args[0], &from, expr->line) || !number_value(args[1], &to, expr->line) ||
                !number_value(args[2], &amount, expr->line)) { free(args); return nil_value(); }
            Value result = { .kind = V_NUMBER, .as.number = from + (to - from) * amount };
            free(args); return result;
        } else if (strcmp(name, "type") == 0 && expr->as.call.count == 1) {
            const char *type_name = "void";
            switch (args[0].kind) {
                case V_NIL: type_name = "void"; break;
                case V_NUMBER: type_name = "number"; break;
                case V_STRING: type_name = "string"; break;
                case V_BOOL: type_name = "boolean"; break;
                case V_FUNCTION: type_name = "function"; break;
                case V_MEMORY: type_name = "memory"; break;
                case V_CLASS: type_name = "class"; break;
                case V_OBJECT: type_name = "object"; break;
            }
            Value result = { .kind = V_STRING, .as.string = copy_range(type_name, strlen(type_name)) };
            free(args); return result;
        } else if (strcmp(name, "length") == 0 && expr->as.call.count == 1) {
            if (args[0].kind != V_STRING) report_error(expr->line, "length expects a string");
            else {
                Value result = { .kind = V_NUMBER, .as.number = (double)strlen(args[0].as.string) };
                free(args); return result;
            }
        } else if (strcmp(name, "tonumber") == 0 && expr->as.call.count == 1) {
            if (args[0].kind == V_NUMBER) { Value result = args[0]; free(args); return result; }
            if (args[0].kind != V_STRING) report_error(expr->line, "tonumber expects a string or number");
            else {
                char *end = NULL;
                errno = 0;
                double parsed = strtod(args[0].as.string, &end);
                while (end && isspace((unsigned char)*end)) ++end;
                if (errno == ERANGE || end == args[0].as.string || !end || *end) report_error(expr->line, "tonumber could not parse the string");
                else { Value result = { .kind = V_NUMBER, .as.number = parsed }; free(args); return result; }
            }
        } else if ((strcmp(name, "abs") == 0 || strcmp(name, "sqrt") == 0 ||
                    strcmp(name, "floor") == 0 || strcmp(name, "ceil") == 0 ||
                    strcmp(name, "round") == 0 || strcmp(name, "sin") == 0 ||
                    strcmp(name, "cos") == 0 || strcmp(name, "tan") == 0 ||
                    strcmp(name, "log") == 0 || strcmp(name, "exp") == 0 || strcmp(name, "sign") == 0) && expr->as.call.count == 1) {
            double x;
            if (!number_value(args[0], &x, expr->line)) { free(args); return nil_value(); }
            double result_number = x;
            if (strcmp(name, "abs") == 0) result_number = fabs(x);
            else if (strcmp(name, "sqrt") == 0) result_number = sqrt(x);
            else if (strcmp(name, "floor") == 0) result_number = floor(x);
            else if (strcmp(name, "ceil") == 0) result_number = ceil(x);
            else if (strcmp(name, "round") == 0) result_number = round(x);
            else if (strcmp(name, "sin") == 0) result_number = sin(x);
            else if (strcmp(name, "cos") == 0) result_number = cos(x);
            else if (strcmp(name, "tan") == 0) result_number = tan(x);
            else if (strcmp(name, "log") == 0) result_number = log(x);
            else if (strcmp(name, "exp") == 0) result_number = exp(x);
            else if (strcmp(name, "sign") == 0) result_number = (x > 0) - (x < 0);
            if (!isfinite(result_number)) report_error(expr->line, "math function produced a non-finite result");
            else { Value result = { .kind = V_NUMBER, .as.number = result_number }; free(args); return result; }
        } else if ((strcmp(name, "hypot") == 0 || strcmp(name, "atan2") == 0) && expr->as.call.count == 2) {
            double x, y;
            if (!number_value(args[0], &x, expr->line) || !number_value(args[1], &y, expr->line)) { free(args); return nil_value(); }
            double result_number = strcmp(name, "hypot") == 0 ? hypot(x, y) : atan2(x, y);
            if (!isfinite(result_number)) report_error(expr->line, "math function produced a non-finite result");
            else { Value result = { .kind = V_NUMBER, .as.number = result_number }; free(args); return result; }
        } else if ((strcmp(name, "radians") == 0 || strcmp(name, "degrees") == 0) && expr->as.call.count == 1) {
            double angle;
            if (!number_value(args[0], &angle, expr->line)) { free(args); return nil_value(); }
            double result_number = strcmp(name, "radians") == 0 ? angle * (3.14159265358979323846 / 180.0) : angle * (180.0 / 3.14159265358979323846);
            if (!isfinite(result_number)) report_error(expr->line, "angle conversion produced a non-finite result");
            else {
            Value result = { .kind = V_NUMBER, .as.number = result_number };
            free(args); return result;
            }
        } else if ((strcmp(name, "pow") == 0 || strcmp(name, "min") == 0 || strcmp(name, "max") == 0) && expr->as.call.count == 2) {
            double x, y;
            if (!number_value(args[0], &x, expr->line) || !number_value(args[1], &y, expr->line)) { free(args); return nil_value(); }
            double result_number = strcmp(name, "pow") == 0 ? pow(x, y) :
                                   (strcmp(name, "min") == 0 ? fmin(x, y) : fmax(x, y));
            if (!isfinite(result_number)) report_error(expr->line, "math function produced a non-finite result");
            else { Value result = { .kind = V_NUMBER, .as.number = result_number }; free(args); return result; }
        } else if (strcmp(name, "memread") == 0 && expr->as.call.count == 2) {
            double index;
            if (args[0].kind != V_MEMORY || !number_value(args[1], &index, expr->line)) report_error(expr->line, "memread expects (memory, index)");
            else if (index < 0 || index >= (double)args[0].as.memory->size || floor(index) != index) report_error(expr->line, "memory index out of bounds");
            else {
                unsigned char byte;
                memory_read(args[0].as.memory, (size_t)index, &byte);
                Value result = { .kind = V_NUMBER, .as.number = byte };
                free(args); return result;
            }
        } else if (strcmp(name, "memwrite") == 0 && expr->as.call.count == 3) {
            double index, byte;
            if (args[0].kind != V_MEMORY || !number_value(args[1], &index, expr->line) || !number_value(args[2], &byte, expr->line)) report_error(expr->line, "memwrite expects (memory, index, byte)");
            else if (index < 0 || index >= (double)args[0].as.memory->size || floor(index) != index || byte < 0 || byte > 255 || floor(byte) != byte) report_error(expr->line, "memwrite index or byte is out of range");
            else {
                memory_write(args[0].as.memory, (size_t)index, (unsigned char)byte);
                free(args); return nil_value();
            }
        } else if (strcmp(name, "tostring") == 0 && expr->as.call.count == 1) {
            char buffer[128];
            if (args[0].kind == V_STRING) { Value result = args[0]; free(args); return result; }
            if (args[0].kind == V_NUMBER) snprintf(buffer, sizeof(buffer), "%.15g", args[0].as.number);
            else if (args[0].kind == V_BOOL) snprintf(buffer, sizeof(buffer), "%s", args[0].as.boolean ? "yes" : "no");
            else snprintf(buffer, sizeof(buffer), "void");
            Value result = { .kind = V_STRING, .as.string = copy_range(buffer, strlen(buffer)) }; free(args); return result;
        }
    }
    if (expr->as.call.callee->kind == E_VARIABLE && find_native(expr->as.call.callee->as.name)) {
        Value result = call_registered_native(expr->as.call.callee->as.name, args, expr->as.call.count, expr->line);
        free(args);
        return result;
    }
    if (!failed) report_error(expr->line, "attempt to call a non-function value");
    free(args); return nil_value();
}

static Value evaluate(Expr *expr, Env *env) {
    if (!expr || failed) return nil_value();
    if (expr->kind == E_VALUE) return expr->as.value;
    if (expr->kind == E_VARIABLE) {
        Value *value = find_value(env, expr->as.name);
        if (!value) { char message[256]; snprintf(message, sizeof(message), "use of undefined variable '%s'", expr->as.name); report_error(expr->line, message); return nil_value(); }
        return *value;
    }
    if (expr->kind == E_CALL) return call_function(expr, env);
    if (expr->kind == E_MEMBER) {
        Value object = evaluate(expr->as.member.object, env);
        if (object.kind != V_OBJECT) { report_error(expr->line, "member access requires an object instance"); return nil_value(); }
        Value *member = find_local_value(object.as.object->fields, expr->as.member.name);
        if (!member) { report_error(expr->line, "object has no such member"); return nil_value(); }
        return *member;
    }
    if (expr->kind == E_UNARY) {
        Value right = evaluate(expr->as.unary.right, env);
        if (strcmp(expr->as.unary.op, "invert") == 0) return (Value){ .kind = V_BOOL, .as.boolean = !truthy(right) };
        double number; if (!number_value(right, &number, expr->line)) return nil_value();
        return (Value){ .kind = V_NUMBER, .as.number = -number };
    }
    const char *op = expr->as.binary.op;
    if (strcmp(op, "define=") == 0) {
        if (expr->as.binary.left->kind != E_VARIABLE) {
            report_error(expr->line, "define = expects a variable name on its left");
            return nil_value();
        }
        Value expected = evaluate(expr->as.binary.right, env);
        if (expected.kind != V_BOOL) {
            report_error(expr->line, "define = expects yes or no on its right");
            return nil_value();
        }
        bool is_declared = find_value(env, expr->as.binary.left->as.name) != NULL;
        return (Value){ .kind = V_BOOL, .as.boolean = is_declared == expected.as.boolean };
    }
    Value left = evaluate(expr->as.binary.left, env);
    if (strcmp(op, "both") == 0) return truthy(left) ? evaluate(expr->as.binary.right, env) : left;
    if (strcmp(op, "either") == 0) return truthy(left) ? left : evaluate(expr->as.binary.right, env);
    Value right = evaluate(expr->as.binary.right, env);
    if (strcmp(op, "==") == 0 || strcmp(op, "~=") == 0) {
        bool equal = left.kind == right.kind;
        if (equal && left.kind == V_NUMBER) equal = left.as.number == right.as.number;
        else if (equal && left.kind == V_STRING) equal = strcmp(left.as.string, right.as.string) == 0;
        else if (equal && left.kind == V_BOOL) equal = left.as.boolean == right.as.boolean;
        else if (equal && left.kind == V_MEMORY) equal = left.as.memory == right.as.memory;
        return (Value){ .kind = V_BOOL, .as.boolean = strcmp(op, "==") == 0 ? equal : !equal };
    }
    if (strcmp(op, "..") == 0 && left.kind == V_STRING && right.kind == V_STRING) {
        size_t a_len = strlen(left.as.string), b_len = strlen(right.as.string);
        char *joined = malloc(a_len + b_len + 1);
        if (!joined) { fputs("out of memory\\n", stderr); exit(2); }
        memcpy(joined, left.as.string, a_len);
        memcpy(joined + a_len, right.as.string, b_len + 1);
        return (Value){ .kind = V_STRING, .as.string = joined };
    }
    if (strcmp(op, "+") == 0 && left.kind == V_STRING && right.kind == V_STRING) {
        size_t a = strlen(left.as.string), b = strlen(right.as.string);
        char *joined = malloc(a + b + 1); memcpy(joined, left.as.string, a); memcpy(joined + a, right.as.string, b + 1);
        return (Value){ .kind = V_STRING, .as.string = joined };
    }
    double a, b;
    if (!number_value(left, &a, expr->line) || !number_value(right, &b, expr->line)) return nil_value();
    if (strcmp(op, "<") == 0) return (Value){ .kind = V_BOOL, .as.boolean = a < b };
    if (strcmp(op, "<=") == 0) return (Value){ .kind = V_BOOL, .as.boolean = a <= b };
    if (strcmp(op, ">") == 0) return (Value){ .kind = V_BOOL, .as.boolean = a > b };
    if (strcmp(op, ">=") == 0) return (Value){ .kind = V_BOOL, .as.boolean = a >= b };
    if (strcmp(op, "+") == 0) return (Value){ .kind = V_NUMBER, .as.number = a + b };
    if (strcmp(op, "-") == 0) return (Value){ .kind = V_NUMBER, .as.number = a - b };
    if (strcmp(op, "*") == 0) return (Value){ .kind = V_NUMBER, .as.number = a * b };
    if (strcmp(op, "**") == 0) {
        double result = pow(a, b);
        if (!isfinite(result)) { report_error(expr->line, "exponentiation produced a non-finite result"); return nil_value(); }
        return (Value){ .kind = V_NUMBER, .as.number = result };
    }
    if (strcmp(op, "/") == 0) {
        if (b == 0) { report_error(expr->line, "division by zero"); return nil_value(); }
        return (Value){ .kind = V_NUMBER, .as.number = a / b };
    }
    if (strcmp(op, "//") == 0) {
        if (b == 0) { report_error(expr->line, "division by zero"); return nil_value(); }
        return (Value){ .kind = V_NUMBER, .as.number = floor(a / b) };
    }
    if (strcmp(op, "%") == 0) {
        if (b == 0) { report_error(expr->line, "division by zero"); return nil_value(); }
        return (Value){ .kind = V_NUMBER, .as.number = fmod(a, b) };
    }
    return nil_value();
}

static bool load_entry_package(const char *name, Env *env, int line) {
    if (strcmp(name, "inout") == 0) { inout_enabled = true; return true; }
    if (strcmp(name, "err") == 0) { err_enabled = true; return true; }
    if (strcmp(name, "filsv") == 0) { filsv_enabled = true; return true; }
    if (strcmp(name, "extlib") == 0) { extlib_enabled = true; return true; }

    const char *libraries[2] = { NULL, NULL };
    size_t count = 0;
    if (strcmp(name, "core") == 0) libraries[count++] = "core";
    else if (strcmp(name, "math") == 0) libraries[count++] = "math";
    else if (strcmp(name, "mathx") == 0) libraries[count++] = "mathx";
    else if (strcmp(name, "string") == 0) {
        libraries[count++] = "strings";
        libraries[count++] = "stringx";
    } else if (strcmp(name, "strings") == 0) libraries[count++] = "strings";
    else if (strcmp(name, "stringx") == 0) libraries[count++] = "stringx";
    else if (strcmp(name, "convert") == 0 || strcmp(name, "conversion") == 0) libraries[count++] = "convert";
    else if (strcmp(name, "logic") == 0) libraries[count++] = "logic";
    else if (strcmp(name, "geometry") == 0) libraries[count++] = "geometry";
    else if (strcmp(name, "geometry3d") == 0) libraries[count++] = "geometry3d";
    else if (strcmp(name, "physics") == 0) libraries[count++] = "physics";
    else if (strcmp(name, "statistics") == 0) libraries[count++] = "statistics";
    else if (strcmp(name, "testing") == 0) libraries[count++] = "testing";
    else if (strcmp(name, "validation") == 0) libraries[count++] = "validation";
    else {
        report_error(line, "unknown entry package");
        return false;
    }

    for (size_t i = 0; i < count && !failed; ++i) {
        const char *source = y_embedded_library(libraries[i]);
        if (!source) {
            report_error(line, "entry package library is missing from this build");
            return false;
        }
        run_source(source, libraries[i], env);
    }
    return !failed;
}

static Result execute(Stmt *stmt, Env *env) {
    if (failed) return (Result){0};
    switch (stmt->kind) {
        case S_LOCAL: define_value(env, stmt->as.variable.name, stmt->as.variable.value ? evaluate(stmt->as.variable.value, env) : nil_value()); break;
        case S_MEMBER_ASSIGN: {
            Value object = evaluate(stmt->as.member_assignment.object, env);
            Value value = evaluate(stmt->as.member_assignment.value, env);
            if (object.kind != V_OBJECT) report_error(stmt->line, "member assignment requires an object instance");
            else { Value *slot = find_local_value(object.as.object->fields, stmt->as.member_assignment.name); if (slot) *slot = value; else define_value(object.as.object->fields, stmt->as.member_assignment.name, value); }
            break;
        }
        case S_ASSIGN: {
            Value value = evaluate(stmt->as.variable.value, env);
            Value *slot = find_value(env, stmt->as.variable.name);
            if (slot) *slot = value; else define_value(env, stmt->as.variable.name, value);
            break;
        }
        case S_EXPR:
            if (stmt->as.expression && stmt->as.expression->kind == E_VARIABLE) {
                Value *candidate = find_value(env, stmt->as.expression->as.name);
                if (candidate && candidate->kind == V_FUNCTION) {
                    Expr invocation = { .kind = E_CALL, .line = stmt->line, .column = stmt->column };
                    invocation.as.call.callee = stmt->as.expression;
                    (void)call_function(&invocation, env);
                    break;
                }
            }
            (void)evaluate(stmt->as.expression, env);
            break;
        case S_OUTPUT: write_value(stdout, evaluate(stmt->as.expression, env)); fputc('\n', stdout); break;
        case S_STREAM_OUTPUT:
            if (!inout_enabled) { report_error_at(stmt->line, stmt->column, "ytd::yout requires !#entryuse <inout>"); break; }
            for (size_t i = 0; i < stmt->as.stream_output.count; ++i) write_value(stdout, evaluate(stmt->as.stream_output.values[i], env));
            if (stmt->as.stream_output.newline) fputc('\n', stdout);
            break;
        case S_STREAM_ERROR:
            if (!err_enabled) { report_error_at(stmt->line, stmt->column, "ytd::yerr requires !#entryuse <err>"); break; }
            for (size_t i = 0; i < stmt->as.stream_output.count; ++i) write_value(stderr, evaluate(stmt->as.stream_output.values[i], env));
            if (stmt->as.stream_output.newline) fputc('\n', stderr);
            break;
        case S_TIMEO: {
            if (!extlib_enabled) { report_error_at(stmt->line, stmt->column, "ytd::timeo requires !#entryuse <extlib>"); break; }
            Value duration_value = evaluate(stmt->as.expression, env);
            double seconds;
            if (!number_value(duration_value, &seconds, stmt->line)) break;
            if (!isfinite(seconds) || seconds < 0.0 || seconds > 86400.0) {
                report_error(stmt->line, "ytd::timeo expects a duration from 0 to 86400 seconds");
                break;
            }
#ifdef _WIN32
            if (seconds > 0.0) Sleep((DWORD)ceil(seconds * 1000.0));
#else
            if (seconds > 0.0) {
                double whole_seconds = floor(seconds);
                struct timespec remaining = {
                    .tv_sec = (time_t)whole_seconds,
                    .tv_nsec = (long)((seconds - whole_seconds) * 1000000000.0)
                };
                while (nanosleep(&remaining, &remaining) != 0 && errno == EINTR) { }
            }
#endif
            break;
        }
        case S_FILE_SAVE: {
            if (!filsv_enabled) { report_error_at(stmt->line, stmt->column, "ytd::filsv requires !#entryuse <filsv>"); break; }
            FILE *file = fopen(stmt->as.file_save.path, "wb");
            if (!file) { char message[512]; snprintf(message, sizeof(message), "cannot create file '%s': %s", stmt->as.file_save.path, strerror(errno)); report_error(stmt->line, message); break; }
            if (stmt->as.file_save.has_contents) write_value(file, evaluate(stmt->as.file_save.contents, env));
            if (fclose(file) != 0) { char message[512]; snprintf(message, sizeof(message), "failed to finish writing file '%s'", stmt->as.file_save.path); report_error(stmt->line, message); }
            break;
        }
        case S_STREAM_INPUT: {
            if (!inout_enabled) { report_error_at(stmt->line, stmt->column, "yin requires !#entryuse <inout>"); break; }
            if (stmt->as.stream_input.prompt) {
                Value prompt = evaluate(stmt->as.stream_input.prompt, env);
                if (prompt.kind != V_STRING) { report_error(stmt->line, "yin prompt must evaluate to a string"); break; }
                fputs(prompt.as.string, stdout);
                fflush(stdout);
            }
            Value input = read_input_line(stmt->line);
            Value *slot = find_value(env, stmt->as.stream_input.name);
            if (slot) *slot = input; else define_value(env, stmt->as.stream_input.name, input);
            break;
        }
        case S_ENTRYUSE:
            (void)load_entry_package(stmt->as.directive_path, env, stmt->line);
            break;
        case S_STATUS: {
            Value status = evaluate(stmt->as.expression, env);
            if (status.kind != V_NUMBER || !isfinite(status.as.number) || floor(status.as.number) != status.as.number || status.as.number < 0 || status.as.number > 255)
                report_error(stmt->line, "stat expects an integer exit status from 0 to 255");
            else program_status = (int)status.as.number;
            break;
        }
        case S_ERROR_OUTPUT: write_value(stderr, evaluate(stmt->as.expression, env)); fputc('\n', stderr); break;
        case S_MEMORY: {
            Value size_value = evaluate(stmt->as.memory.size, env); double size;
            if (!number_value(size_value, &size, stmt->line)) break;
            if (size < 0 || size > 16777216 || floor(size) != size) { report_error(stmt->line, "memory size must be an integer from 0 to 16777216"); break; }
            Memory *memory = memory_create((size_t)size);
            if (!memory) { report_error(stmt->line, "unable to allocate memory buffer"); break; }
            Value value = { .kind = V_MEMORY, .as.memory = memory };
            Value *slot = find_value(env, stmt->as.memory.name);
            if (slot) *slot = value; else define_value(env, stmt->as.memory.name, value);
            break;
        }
        case S_INCLUDE: {
            Value path = evaluate(stmt->as.expression, env);
            if (path.kind != V_STRING) { report_error(stmt->line, "!#libinc expects a quoted .hlypp path"); break; }
            size_t path_length = strlen(path.as.string);
            if (path_length <= 6 || strcmp(path.as.string + path_length - 6, ".hlypp") != 0) {
                report_error(stmt->line, "!#libinc imports must name a .hlypp Header Library Y file");
                break;
            }
            char *source = read_entire_file(path.as.string, NULL);
            if (source) { run_source(source, path.as.string, env); free(source); }
            else failed = true;
            break;
        }
        case S_EMBEDDED_INCLUDE: {
            const char *path = stmt->as.embedded_library;
            const char *filename = strrchr(path, '/');
            filename = filename ? filename + 1 : path;
            size_t filename_length = strlen(filename);
            if (filename_length <= 6 || strcmp(filename + filename_length - 6, ".hlypp") != 0) {
                report_error(stmt->line, "embedded imports must name a .hlypp file");
                break;
            }
            char *library_name = copy_range(filename, filename_length - 6);
            const char *source = y_embedded_library(library_name);
            if (!source) {
                char message[256];
                snprintf(message, sizeof(message), "unknown embedded library '%%%s%%'", path);
                report_error(stmt->line, message);
                free(library_name);
                break;
            }
            run_source(source, library_name, env);
            free(library_name);
            break;
        }
        case S_YENABLE: y_import_enabled = strcmp(stmt->as.directive_path, "1") == 0; break;
        case S_YIMPORT: {
            const char *path = stmt->as.directive_path;
            size_t path_length = strlen(path);
            if (!y_import_enabled) { report_error(stmt->line, "!#yimport requires !#yenable = 1 first"); break; }
            if (path_length <= 5 || strcmp(path + path_length - 5, ".ysrc") != 0) { report_error(stmt->line, "!#yimport must name a .ysrc Y_ source file"); break; }
            char *module_source = read_entire_file(path, NULL);
            if (module_source) { run_source(module_source, path, env); free(module_source); } else failed = true;
            break;
        }
        case S_ADEQUIT: {
            Value path = evaluate(stmt->as.expression, env);
            if (path.kind != V_STRING) { report_error(stmt->line, "!#adeq expects a quoted .yaq path"); break; }
            size_t path_length = strlen(path.as.string);
            if (path_length <= 4 || strcmp(path.as.string + path_length - 4, ".yaq") != 0) {
                report_error(stmt->line, "Adequit imports must name a .yaq file");
                break;
            }
            char *source = read_entire_file(path.as.string, NULL);
            if (source) { run_source(source, path.as.string, env); free(source); }
            else failed = true;
            break;
        }
        case S_CLASS: {
            Class *class_type = calloc(1, sizeof(*class_type));
            if (!class_type) { fputs("out of memory\\n", stderr); exit(2); }
            class_type->name = stmt->as.class_decl.name;
            class_type->parent_name = stmt->as.class_decl.parent_name;
            class_type->body = stmt->as.class_decl.body;
            class_type->closure = env;
            define_value(env, class_type->name, (Value){ .kind = V_CLASS, .as.class_type = class_type });
            break;
        }
        case S_FUNCTION: {
            Function *function = calloc(1, sizeof(*function));
            function->name = stmt->as.function.name; function->params = stmt->as.function.params;
            function->param_count = stmt->as.function.count; function->body = stmt->as.function.body; function->closure = env; function->dodef = stmt->as.function.dodef; function->funemp = stmt->as.function.funemp;
            Value value = { .kind = V_FUNCTION, .as.function = function };
            define_value(env, function->name, value); break;
        }
        case S_DEFER:
            if (env->deferred_count == env->deferred_capacity) {
                size_t capacity = env->deferred_capacity ? env->deferred_capacity * 2 : 4;
                Expr **grown = realloc(env->deferred, capacity * sizeof(*grown));
                if (!grown) { report_error(stmt->line, "unable to register deferred cleanup"); break; }
                env->deferred = grown;
                env->deferred_capacity = capacity;
            }
            env->deferred[env->deferred_count++] = stmt->as.expression;
            break;
        case S_RETURN: return (Result){ .returned = true, .value = stmt->as.returned.value ? evaluate(stmt->as.returned.value, env) : nil_value() };
        case S_BREAK: return (Result){ .broke = true };
        case S_IF: return execute_list(truthy(evaluate(stmt->as.conditional.condition, env)) ? stmt->as.conditional.yes : stmt->as.conditional.no, env);
        case S_LPDO: {
            if (!extlib_enabled) { report_error_at(stmt->line, stmt->column, "lpdo requires !#entryuse <extlib>"); break; }
            Result initialized = execute(stmt->as.lpdo.init, env);
            if (initialized.returned || initialized.broke) return initialized;
            size_t iterations = 0;
            while (truthy(evaluate(stmt->as.lpdo.condition, env)) && !failed) {
                if (++iterations > 1000000) { report_error(stmt->line, "loop iteration limit exceeded"); break; }
                Result result = execute_list(stmt->as.lpdo.body, env);
                if (result.returned) return result;
                if (result.broke) break;
                Result updated = execute(stmt->as.lpdo.update, env);
                if (updated.returned || updated.broke) return updated;
            }
            break;
        }
        case S_WHILE: {
            size_t iterations = 0;
            while (truthy(evaluate(stmt->as.loop.condition, env)) && !failed) {
                if (++iterations > 1000000) { report_error(stmt->line, "loop iteration limit exceeded"); break; }
                Result result = execute_list(stmt->as.loop.body, env);
                if (result.returned) return result;
                if (result.broke) break;
            }
            break;
        }
    }
    return (Result){0};
}

static Result execute_list(Stmt *stmt, Env *env) {
    for (; stmt && !failed; stmt = stmt->next) {
        Result result = execute(stmt, env);
        if (result.returned || result.broke) return result;
    }
    return (Result){0};
}

static unsigned source_depth;
static bool runtime_defer_entry;
static bool run_source(const char *source, const char *path, Env *env) {
    unsigned diagnostics_before = diagnostic_count;
    if (source_depth >= 64) {
        report_error(1, "source import depth limit exceeded");
        return false;
    }
    ++source_depth;
    const char *old_path = active_path; active_path = path;
    const char *old_source = active_source_text; active_source_text = source;
    size_t path_length = path ? strlen(path) : 0;
    bool is_header_library = path && path_length >= 6 && strcmp(path + path_length - 6, ".hlypp") == 0;
    bool is_legacy_source = path && path_length >= 5 && strcmp(path + path_length - 5, ".ysrc") == 0;
    Parser parser = { .path = path, .header_library = is_header_library, .legacy_source = is_legacy_source };
    tokenize(&parser, source);
    Stmt *program = failed ? NULL : parse_block(&parser, false, false);
    if (!failed && peek(&parser)->kind != T_EOF) report_error(peek(&parser)->line, "unexpected trailing input");
    if (!failed && diagnostic_count == diagnostics_before) {
        execute_list(program, env);
        bool declares_entry_main = false;
        for (Stmt *declaration = program; declaration; declaration = declaration->next) {
            if (declaration->kind == S_FUNCTION && (declaration->as.function.dodef || declaration->as.function.funemp) &&
                strcmp(declaration->as.function.name, "main") == 0) {
                declares_entry_main = true;
                break;
            }
        }
        if (!failed && !runtime_defer_entry && source_depth == 1 && env->parent == NULL && declares_entry_main) {
            Value *entry = find_value(env, "main");
            if (entry && entry->kind == V_FUNCTION &&
                (entry->as.function->dodef || entry->as.function->funemp)) {
                Function *function = entry->as.function;
                if (function->param_count != 0) {
                    report_error(1, "automatically invoked main() must not declare parameters");
                } else {
                    Env *call_env = new_env(function->closure);
                    (void)execute_list(function->body, call_env);
                    run_deferred(call_env);
                }
            }
        }
    }
    active_path = old_path;
    active_source_text = old_source;
    --source_depth;
    return !failed && diagnostic_count == diagnostics_before;
}

int ypp_runtime_run_source(const char *source, const char *path) {
    failed = false;
    diagnostic_count = 0;
    y_import_enabled = false;
    inout_enabled = false;
    err_enabled = false;
    filsv_enabled = false;
    extlib_enabled = false;
    program_status = 0;
    runtime_defer_entry = false;
    if (!source) { report_error(1, "missing embedded source"); return 2; }
    Env *globals = new_env(NULL);
    (void)run_source(source, path ? path : "<embedded>", globals);
    return failed ? 1 : program_status;
}

typedef struct {
    const char *source;
    const char *path;
    bool entry;
} RegisteredSource;

static RegisteredSource *registered_sources;
static size_t registered_source_count;
static size_t registered_source_capacity;

int ypp_runtime_register_source(const char *source, const char *path, int entry) {
    if (!source || !path) return 0;
    if (registered_source_count == registered_source_capacity) {
        size_t capacity = registered_source_capacity ? registered_source_capacity * 2 : 8;
        RegisteredSource *grown = realloc(registered_sources, capacity * sizeof(*grown));
        if (!grown) return 0;
        registered_sources = grown;
        registered_source_capacity = capacity;
    }
    registered_sources[registered_source_count++] = (RegisteredSource){ source, path, entry != 0 };
    return 1;
}

int ypp_runtime_run_registered_sources(void) {
    failed = false;
    diagnostic_count = 0;
    y_import_enabled = false;
    inout_enabled = false;
    err_enabled = false;
    filsv_enabled = false;
    extlib_enabled = false;
    program_status = 0;
    if (registered_source_count == 0) {
        report_error(1, "no runtime-backed Y++ source units were registered");
        return 1;
    }

    Env *globals = new_env(NULL);
    runtime_defer_entry = true;
    /* Load helpers before the entry unit so all declarations exist before main runs. */
    for (int entry_pass = 0; entry_pass <= 1 && !failed; ++entry_pass) {
        for (size_t i = 0; i < registered_source_count && !failed; ++i) {
            if ((registered_sources[i].entry ? 1 : 0) != entry_pass) continue;
            (void)run_source(registered_sources[i].source, registered_sources[i].path, globals);
        }
    }
    runtime_defer_entry = false;

    if (!failed) {
        Value *entry = find_value(globals, "main");
        if (!entry || entry->kind != V_FUNCTION ||
            (!entry->as.function->dodef && !entry->as.function->funemp)) {
            report_error(1, "linked Y++ program has no main() function");
        } else if (entry->as.function->param_count != 0) {
            report_error(1, "automatically invoked main() must not declare parameters");
        } else {
            Env *call_env = new_env(entry->as.function->closure);
            (void)execute_list(entry->as.function->body, call_env);
            run_deferred(call_env);
        }
    }
    return failed ? 1 : program_status;
}

typedef struct {
    bool inout;
    bool err;
    bool filsv;
    bool extlib;
} EntryValidationState;

typedef struct {
    const char **names;
    size_t count;
    size_t capacity;
} SemanticNames;

static SemanticNames semantic_globals;
static bool semantic_allow_external_calls;

static void semantic_add(SemanticNames *names, const char *name) {
    if (!name || !*name) return;
    for (size_t i = 0; i < names->count; ++i)
        if (strcmp(names->names[i], name) == 0) return;
    if (names->count == names->capacity) {
        size_t capacity = names->capacity ? names->capacity * 2 : 16;
        const char **grown = realloc(names->names, capacity * sizeof(*grown));
        if (!grown) { fputs("out of memory\\n", stderr); exit(2); }
        names->names = grown;
        names->capacity = capacity;
    }
    names->names[names->count++] = name;
}

static bool semantic_has(const SemanticNames *names, const char *name) {
    if (!names || !name) return false;
    for (size_t i = 0; i < names->count; ++i)
        if (strcmp(names->names[i], name) == 0) return true;
    return false;
}

static bool semantic_builtin(const char *name) {
    static const char *const builtins[] = {
        "input", "type", "tonumber", "tostring", "length", "abs", "sqrt",
        "floor", "ceil", "round", "pow", "min", "max", "sin", "cos",
        "tan", "log", "exp", "sign", "isnumber", "isstring", "isboolean",
        "isvoid", "upper", "lower", "contains", "startswith", "endswith",
        "substring", "replace", "repeat", "reverse", "charat", "isfinite",
        "isnan", "hypot", "atan2", "radians", "degrees", "sum", "average",
        "clamp", "lerp", "memread", "memwrite", "this"
    };
    for (size_t i = 0; i < sizeof(builtins) / sizeof(builtins[0]); ++i)
        if (strcmp(name, builtins[i]) == 0) return true;
    return find_native(name) != NULL;
}

static void semantic_collect_globals(Stmt *stmt) {
    for (; stmt; stmt = stmt->next) {
        switch (stmt->kind) {
            case S_LOCAL: case S_ASSIGN:
                semantic_add(&semantic_globals, stmt->as.variable.name); break;
            case S_FUNCTION:
                semantic_add(&semantic_globals, stmt->as.function.name); break;
            case S_CLASS:
                semantic_add(&semantic_globals, stmt->as.class_decl.name); break;
            case S_MEMORY:
                semantic_add(&semantic_globals, stmt->as.memory.name); break;
            case S_STREAM_INPUT:
                semantic_add(&semantic_globals, stmt->as.stream_input.name); break;
            default: break;
        }
    }
}

static void semantic_collect_locals(Stmt *stmt, SemanticNames *locals) {
    for (; stmt; stmt = stmt->next) {
        switch (stmt->kind) {
            case S_LOCAL: case S_ASSIGN:
                semantic_add(locals, stmt->as.variable.name); break;
            case S_MEMORY:
                semantic_add(locals, stmt->as.memory.name); break;
            case S_STREAM_INPUT:
                semantic_add(locals, stmt->as.stream_input.name); break;
            case S_FUNCTION:
                semantic_add(locals, stmt->as.function.name); break;
            case S_CLASS:
                semantic_add(locals, stmt->as.class_decl.name); break;
            case S_IF:
                semantic_collect_locals(stmt->as.conditional.yes, locals);
                semantic_collect_locals(stmt->as.conditional.no, locals);
                break;
            case S_WHILE:
                semantic_collect_locals(stmt->as.loop.body, locals);
                break;
            case S_LPDO:
                semantic_collect_locals(stmt->as.lpdo.init, locals);
                semantic_collect_locals(stmt->as.lpdo.body, locals);
                break;
            default: break;
        }
    }
}

static bool semantic_known(const SemanticNames *locals, const char *name) {
    return semantic_has(locals, name) || semantic_has(&semantic_globals, name) || semantic_builtin(name);
}

static bool semantic_check_expr(Expr *expr, const SemanticNames *locals) {
    if (!expr || failed) return !failed;
    switch (expr->kind) {
        case E_VALUE: return true;
        case E_VARIABLE:
            if (!semantic_known(locals, expr->as.name)) {
                char message[256];
                snprintf(message, sizeof(message), "use of undefined variable '%s'", expr->as.name);
                report_error_at(expr->line, expr->column, message);
                return false;
            }
            return true;
        case E_UNARY:
            return semantic_check_expr(expr->as.unary.right, locals);
        case E_BINARY:
            if (strcmp(expr->as.binary.op, "define=") != 0 &&
                !semantic_check_expr(expr->as.binary.left, locals)) return false;
            return semantic_check_expr(expr->as.binary.right, locals);
        case E_CALL:
            if (expr->as.call.callee && expr->as.call.callee->kind == E_VARIABLE &&
                semantic_allow_external_calls && !semantic_known(locals, expr->as.call.callee->as.name)) {
                /* Separate object compilation may legitimately reference a function
                   defined in another .ysro; the linker resolves it later. */
            } else if (!semantic_check_expr(expr->as.call.callee, locals)) return false;
            for (size_t i = 0; i < expr->as.call.count; ++i)
                if (!semantic_check_expr(expr->as.call.args[i], locals)) return false;
            return true;
        case E_MEMBER:
            return semantic_check_expr(expr->as.member.object, locals);
    }
    return true;
}

static bool semantic_check_statements(Stmt *stmt, const SemanticNames *parent, bool in_class) {
    SemanticNames locals = {0};
    if (parent) for (size_t i = 0; i < parent->count; ++i) semantic_add(&locals, parent->names[i]);
    semantic_collect_locals(stmt, &locals);
    if (in_class) semantic_add(&locals, "this");

    for (; stmt && !failed; stmt = stmt->next) {
        switch (stmt->kind) {
            case S_LOCAL:
            case S_ASSIGN:
                if (!semantic_check_expr(stmt->as.variable.value, &locals)) goto invalid;
                break;
            case S_MEMORY:
                if (!semantic_check_expr(stmt->as.memory.size, &locals)) goto invalid;
                break;
            case S_FUNCTION: {
                SemanticNames function_scope = {0};
                for (size_t i = 0; i < locals.count; ++i) semantic_add(&function_scope, locals.names[i]);
                if (in_class) semantic_add(&function_scope, "this");
                for (size_t i = 0; i < stmt->as.function.count; ++i)
                    semantic_add(&function_scope, stmt->as.function.params[i]);
                semantic_collect_locals(stmt->as.function.body, &function_scope);
                if (!semantic_check_statements(stmt->as.function.body, &function_scope, in_class)) {
                    free(function_scope.names);
                    goto invalid;
                }
                free(function_scope.names);
                break;
            }
            case S_CLASS:
                if (!semantic_check_statements(stmt->as.class_decl.body, &locals, true)) goto invalid;
                break;
            case S_DEFER:
            case S_EXPR:
            case S_OUTPUT:
            case S_ERROR_OUTPUT:
            case S_STATUS:
            case S_TIMEO:
                /* In separately compiled objects, a bare identifier statement
                   is a zero-argument function call. Its definition may live in
                   another source unit and be resolved when the objects link. */
                if (stmt->kind == S_EXPR &&
                    stmt->as.expression &&
                    stmt->as.expression->kind == E_VARIABLE &&
                    semantic_allow_external_calls &&
                    !semantic_known(&locals, stmt->as.expression->as.name)) {
                    break;
                }
                if (!semantic_check_expr(stmt->as.expression, &locals)) goto invalid;
                break;
            case S_RETURN:
                if (!semantic_check_expr(stmt->as.returned.value, &locals)) goto invalid;
                break;
            case S_IF:
                if (!semantic_check_expr(stmt->as.conditional.condition, &locals) ||
                    !semantic_check_statements(stmt->as.conditional.yes, &locals, in_class) ||
                    !semantic_check_statements(stmt->as.conditional.no, &locals, in_class)) goto invalid;
                break;
            case S_WHILE:
                if (!semantic_check_expr(stmt->as.loop.condition, &locals) ||
                    !semantic_check_statements(stmt->as.loop.body, &locals, in_class)) goto invalid;
                break;
            case S_LPDO:
                if (!stmt->as.lpdo.init || !stmt->as.lpdo.update ||
                    !semantic_check_expr(stmt->as.lpdo.init->as.variable.value, &locals) ||
                    !semantic_check_expr(stmt->as.lpdo.condition, &locals) ||
                    !semantic_check_expr(stmt->as.lpdo.update->as.variable.value, &locals) ||
                    !semantic_check_statements(stmt->as.lpdo.body, &locals, in_class)) goto invalid;
                break;
            case S_MEMBER_ASSIGN:
                if (!semantic_check_expr(stmt->as.member_assignment.object, &locals) ||
                    !semantic_check_expr(stmt->as.member_assignment.value, &locals)) goto invalid;
                break;
            case S_STREAM_OUTPUT:
            case S_STREAM_ERROR:
                for (size_t i = 0; i < stmt->as.stream_output.count; ++i)
                    if (!semantic_check_expr(stmt->as.stream_output.values[i], &locals)) goto invalid;
                break;
            case S_STREAM_INPUT:
                if (!semantic_check_expr(stmt->as.stream_input.prompt, &locals)) goto invalid;
                break;
            case S_FILE_SAVE:
                if (!semantic_check_expr(stmt->as.file_save.contents, &locals)) goto invalid;
                break;
            default: break;
        }
    }
    free(locals.names);
    return !failed;
invalid:
    free(locals.names);
    return false;
}


static bool check_source_recursive(const char *source, const char *path, unsigned depth, EntryValidationState *entries);

static bool check_statement_imports(Stmt *stmt, unsigned depth, bool *y_enabled, EntryValidationState *entries) {
    /* Entry declarations are program-wide: functions from imported headers may
       only be called after the importing source has enabled their entries. */
    for (Stmt *directive = stmt; directive; directive = directive->next) {
        if (directive->kind != S_ENTRYUSE) continue;
        const char *name = directive->as.directive_path;
        if (strcmp(name, "inout") == 0) entries->inout = true;
        else if (strcmp(name, "err") == 0) entries->err = true;
        else if (strcmp(name, "filsv") == 0) entries->filsv = true;
        else if (strcmp(name, "extlib") == 0) entries->extlib = true;
    }

    for (; stmt && !failed; stmt = stmt->next) {
        if (stmt->kind == S_STREAM_OUTPUT && !entries->inout) {
            report_error_at(stmt->line, stmt->column, "ytd::yout requires !#entryuse <inout>");
            return false;
        }
        if (stmt->kind == S_STREAM_INPUT && !entries->inout) {
            report_error_at(stmt->line, stmt->column, "yin requires !#entryuse <inout>");
            return false;
        }
        if (stmt->kind == S_STREAM_ERROR && !entries->err) {
            report_error_at(stmt->line, stmt->column, "ytd::yerr requires !#entryuse <err>");
            return false;
        }
        if (stmt->kind == S_FILE_SAVE && !entries->filsv) {
            report_error_at(stmt->line, stmt->column, "ytd::filsv requires !#entryuse <filsv>");
            return false;
        }
        if (stmt->kind == S_TIMEO && !entries->extlib) {
            report_error_at(stmt->line, stmt->column, "ytd::timeo requires !#entryuse <extlib>");
            return false;
        }
        if (stmt->kind == S_LPDO && !entries->extlib) {
            report_error_at(stmt->line, stmt->column, "lpdo requires !#entryuse <extlib>");
            return false;
        }
        if (stmt->kind == S_INCLUDE) {
            Expr *path_expr = stmt->as.expression;
            if (!path_expr || path_expr->kind != E_VALUE || path_expr->as.value.kind != V_STRING) {
                report_error(stmt->line, "!#libinc expects a quoted .hlypp path");
                return false;
            }
            const char *path = path_expr->as.value.as.string;
            size_t length = strlen(path);
            if (length <= 6 || strcmp(path + length - 6, ".hlypp") != 0) {
                report_error(stmt->line, "!#libinc imports must name a .hlypp Header Library Y file");
                return false;
            }
            char *library_source = read_entire_file(path, NULL);
            if (!library_source) { failed = true; return false; }
            bool okay = check_source_recursive(library_source, path, depth + 1, entries);
            free(library_source);
            if (!okay) return false;
        } else if (stmt->kind == S_YENABLE) {
            *y_enabled = strcmp(stmt->as.directive_path, "1") == 0;
        } else if (stmt->kind == S_YIMPORT) {
            const char *path = stmt->as.directive_path;
            size_t length = strlen(path);
            if (!*y_enabled) { report_error(stmt->line, "!#yimport requires !#yenable = 1 first"); return false; }
            if (length <= 5 || strcmp(path + length - 5, ".ysrc") != 0) { report_error(stmt->line, "!#yimport must name a .ysrc Y_ source file"); return false; }
            char *module_source = read_entire_file(path, NULL);
            if (!module_source) { failed = true; return false; }
            bool okay = check_source_recursive(module_source, path, depth + 1, entries);
            free(module_source);
            if (!okay) return false;
        } else if (stmt->kind == S_ADEQUIT) {
            Expr *path_expr = stmt->as.expression;
            if (!path_expr || path_expr->kind != E_VALUE || path_expr->as.value.kind != V_STRING) {
                report_error(stmt->line, "!#adeq expects a quoted .yaq path");
                return false;
            }
            const char *path = path_expr->as.value.as.string;
            size_t length = strlen(path);
            if (length <= 4 || strcmp(path + length - 4, ".yaq") != 0) {
                report_error(stmt->line, "Adequit imports must name a .yaq file");
                return false;
            }
            char *tool_source = read_entire_file(path, NULL);
            if (!tool_source) { failed = true; return false; }
            bool okay = check_source_recursive(tool_source, path, depth + 1, entries);
            free(tool_source);
            if (!okay) return false;
        } else if (stmt->kind == S_EMBEDDED_INCLUDE) {
            const char *path = stmt->as.embedded_library;
            const char *filename = strrchr(path, '/');
            filename = filename ? filename + 1 : path;
            size_t length = strlen(filename);
            if (length <= 6 || strcmp(filename + length - 6, ".hlypp") != 0) {
                report_error(stmt->line, "embedded imports must name a .hlypp file");
                return false;
            }
            char *library_name = copy_range(filename, length - 6);
            const char *library_source = y_embedded_library(library_name);
            if (!library_source) {
                char message[256];
                snprintf(message, sizeof(message), "unknown embedded library '%%%s%%'", path);
                report_error(stmt->line, message);
                free(library_name);
                return false;
            }
            bool okay = check_source_recursive(library_source, library_name, depth + 1, entries);
            free(library_name);
            if (!okay) return false;
        }
        if ((stmt->kind == S_FUNCTION || stmt->kind == S_CLASS) &&
            !check_statement_imports(stmt->kind == S_FUNCTION ? stmt->as.function.body : stmt->as.class_decl.body, depth, y_enabled, entries)) return false;
        if (stmt->kind == S_IF &&
            (!check_statement_imports(stmt->as.conditional.yes, depth, y_enabled, entries) ||
             !check_statement_imports(stmt->as.conditional.no, depth, y_enabled, entries))) return false;
        if (stmt->kind == S_WHILE &&
            !check_statement_imports(stmt->as.loop.body, depth, y_enabled, entries)) return false;
        if (stmt->kind == S_LPDO &&
            !check_statement_imports(stmt->as.lpdo.body, depth, y_enabled, entries)) return false;
    }
    return !failed;
}

static bool check_source_recursive(const char *source, const char *path, unsigned depth, EntryValidationState *entries) {
    unsigned diagnostics_before = diagnostic_count;
    if (depth >= 64) {
        report_error(1, "source import depth limit exceeded");
        return false;
    }
    const char *old_path = active_path;
    const char *old_source = active_source_text;
    active_path = path ? path : "<input>";
    active_source_text = source;
    size_t path_length = path ? strlen(path) : 0;
    bool is_header_library = path && path_length >= 6 && strcmp(path + path_length - 6, ".hlypp") == 0;
    bool is_legacy_source = path && path_length >= 5 && strcmp(path + path_length - 5, ".ysrc") == 0;
    Parser parser = { .path = active_path, .header_library = is_header_library, .legacy_source = is_legacy_source };
    tokenize(&parser, source);
    Stmt *program = failed ? NULL : parse_block(&parser, false, false);
    if (!failed && peek(&parser)->kind != T_EOF)
        report_error(peek(&parser)->line, "unexpected trailing input");
    bool y_enabled = false;
    if (!failed) semantic_collect_globals(program);
    bool okay = !failed && diagnostic_count == diagnostics_before && check_statement_imports(program, depth, &y_enabled, entries);
    if (okay) okay = semantic_check_statements(program, NULL, false);
    active_path = old_path;
    active_source_text = old_source;
    return okay && diagnostic_count == diagnostics_before;
}

int ypp_runtime_check_file_ex(const char *path, int allow_external_calls) {
    semantic_allow_external_calls = allow_external_calls != 0;
    failed = false;
    diagnostic_count = 0;
    active_path = path ? path : "<input>";
    if (!path) { report_error(1, "missing source path"); return 2; }
    size_t length = strlen(path);
    if (length <= 6 || strcmp(path + length - 6, ".ysrpp") != 0) {
        report_error(1, "YPP source files must use the .ysrpp extension");
        return 2;
    }
    char *source = read_entire_file(path, NULL);
    if (!source) return 1;
    free(semantic_globals.names);
    semantic_globals = (SemanticNames){0};
    EntryValidationState entries = { false, false, false, false };
    bool okay = check_source_recursive(source, path, 0, &entries);
    free(source);
    return (okay && diagnostic_count == 0 && !failed) ? 0 : 1;
}

int ypp_runtime_check_file(const char *path) {
    return ypp_runtime_check_file_ex(path, 0);
}

int ypp_runtime_main(int argc, char **argv) {
    Env *globals = new_env(NULL);
    program_status = 0;
    inout_enabled = false;
    err_enabled = false;
    filsv_enabled = false;
    extlib_enabled = false;
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        printf("YPP %s\n", YPP_VERSION);
        return 0;
    }
    if (argc > 2) { fprintf(stderr, "usage: %s [--version | script.ysrpp]\n", argv[0]); return 2; }
    if (argc == 2) {
        char *source = read_entire_file(argv[1], NULL);
        if (!source) return 1;
        run_source(source, argv[1], globals); free(source);
        return failed ? 1 : program_status;
    }
    char line[4096];
    fputs("YPP interactive mode (Ctrl-D to exit)\n", stdout);
    while (fputs("ypp> ", stdout), fflush(stdout), fgets(line, sizeof(line), stdin)) {
        failed = false;
        if (!run_source(line, "<repl>", globals)) failed = false;
    }
    return 0;
}