/* ============================================================
 * src/lexer.c —— 词法分析器
 *
 * 规则：
 *   * 换行即语句分隔符，分号可省略
 *   * 行注释 //，块注释（可嵌套）
 *   * 字符串用单双引号，模板字符串用反引号并支持 ${{} 插值
 *   * 数字支持 12 / 1.5 / 1e3
 *   * 运算符按最长匹配切分
 * ============================================================ */
#include "mx.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#define CHAR_SINGLE_QUOTE 39
#define CHAR_BACKTICK 96

static const char *KEYWORDS[] = {
    "let", "const", "fn", "return", "if", "else", "while", "for", "in",
    "break", "continue", "class", "match", "try", "catch", "finally",
    "throw", "import", "and", "or", "not", "true", "false", "null",
    "this", "new", "super", "extends", NULL
};

static const char *OPERATORS[] = {
    "|>", "=>", "==", "!=", "<=", ">=", "&&", "||", "??", "..", "->",
    "+=", "-=", "*=", "/=", "%=", "?.",
    "+", "-", "*", "/", "%", "!", "<", ">", "=",
    "(", ")", "[", "]", "{", "}", ",", ".", ";", ":", "|", NULL
};

int mx_is_keyword(const char *word) {
    for (int i = 0; KEYWORDS[i]; i++) {
        if (strcmp(KEYWORDS[i], word) == 0) return 1;
    }
    return 0;
}

const char *mx_describe_token(const Token *tok) {
    static char buf[128];
    if (!tok) return "end of input";
    switch (tok->type) {
        case TOKEN_EOF: return "end of input";
        case TOKEN_NEWLINE: return "end of line";
        case TOKEN_IDENT: snprintf(buf, sizeof(buf), "identifier \"%s\"", tok->text); return buf;
        case TOKEN_KEYWORD: snprintf(buf, sizeof(buf), "keyword \"%s\"", tok->text); return buf;
        case TOKEN_NUMBER: snprintf(buf, sizeof(buf), "number %g", tok->number); return buf;
        case TOKEN_STRING: return "string literal";
        case TOKEN_TEMPLATE: return "template literal";
        default: snprintf(buf, sizeof(buf), "operator \"%s\"", tok->text); return buf;
    }
}

static void tokens_push(TokenList *list, Token tok) {
    if (list->count >= list->capacity) {
        int cap = list->capacity ? list->capacity * 2 : 64;
        Token *items = (Token *)mx_calloc((size_t)cap, sizeof(Token));
        if (list->count) memcpy(items, list->items, (size_t)list->count * sizeof(Token));
        list->items = items;
        list->capacity = cap;
    }
    list->items[list->count++] = tok;
}

static void lex_error(MxError *err, int line, const char *fmt, ...) {
    va_list args;
    err->status = MX_ERR_LEX;
    err->line = line;
    va_start(args, fmt);
    vsnprintf(err->message, sizeof(err->message), fmt, args);
    va_end(args);
}

static int is_ident_start(char c) {
    return isalpha((unsigned char)c) || c == '_';
}

static int is_ident_part(char c) {
    return isalnum((unsigned char)c) || c == '_';
}

/* 读取转义序列，返回消耗的字符数（不含起始反斜杠） */
static int read_escape(const char *src, size_t len, size_t i, char *out) {
    char c = src[i + 1];
    switch (c) {
        case 'n': out[0] = '\n'; return 1;
        case 't': out[0] = '\t'; return 1;
        case 'r': out[0] = '\r'; return 1;
        case '0': out[0] = '\0'; return 1;
        case '\\': out[0] = '\\'; return 1;
        case '"': out[0] = '"'; return 1;
        case CHAR_SINGLE_QUOTE: out[0] = CHAR_SINGLE_QUOTE; return 1;
        case 'x': {
            char hex[3] = {0};
            if (i + 3 >= len) return -1;
            hex[0] = src[i + 2];
            hex[1] = src[i + 3];
            out[0] = (char)strtol(hex, NULL, 16);
            return 3;
        }
        case 'u': {
            if (i + 2 < len && src[i + 2] == '{') {
                size_t end = i + 3;
                while (end < len && src[end] != '}') end++;
                if (end >= len) return -1;
                char hex[16];
                size_t n = end - (i + 3);
                if (n >= sizeof(hex)) return -1;
                memcpy(hex, src + i + 3, n);
                hex[n] = '\0';
                unsigned long cp = strtoul(hex, NULL, 16);
                if (cp < 0x80) {
                    out[0] = (char)cp;
                    return (int)(end + 1 - i);
                } else if (cp < 0x800) {
                    out[0] = (char)(0xC0 | (cp >> 6));
                    out[1] = (char)(0x80 | (cp & 0x3F));
                    return (int)(end + 1 - i) + 1;
                } else {
                    out[0] = (char)(0xE0 | (cp >> 12));
                    out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
                    out[2] = (char)(0x80 | (cp & 0x3F));
                    return (int)(end + 1 - i) + 2;
                }
            }
            return -1;
        }
        case '\0': return -1;
        default: out[0] = c; return 1;
    }
}

static void parts_push(TemplatePart **parts, int *count, int *cap, TemplatePart part) {
    if (*count >= *cap) {
        int next = *cap ? *cap * 2 : 4;
        TemplatePart *grown = (TemplatePart *)mx_calloc((size_t)next, sizeof(TemplatePart));
        if (*count) memcpy(grown, *parts, (size_t)(*count) * sizeof(TemplatePart));
        *parts = grown;
        *cap = next;
    }
    (*parts)[(*count)++] = part;
}

int mx_tokenize(const char *source, const char *filename, TokenList *out, MxError *err) {
    size_t len = strlen(source);
    size_t i = 0;
    int line = 1;
    int col = 1;

    out->items = NULL;
    out->count = 0;
    out->capacity = 0;

    while (i < len) {
        char c = source[i];

        if (c == '\n') {
            Token tok;
            memset(&tok, 0, sizeof(tok));
            tok.type = TOKEN_NEWLINE;
            tok.text = mx_strdup("\n");
            tok.line = line;
            tok.col = col;
            tokens_push(out, tok);
            i++;
            line++;
            col = 1;
            continue;
        }
        if (c == '\r') { i++; continue; }
        if (c == ' ' || c == '\t') { i++; col++; continue; }

        /* 行注释 */
        if (c == '/' && i + 1 < len && source[i + 1] == '/') {
            while (i < len && source[i] != '\n') { i++; col++; }
            continue;
        }

        /* 块注释 */
        if (c == '/' && i + 1 < len && source[i + 1] == '*') {
            int start_line = line;
            int depth = 1;
            i += 2;
            col += 2;
            while (i < len && depth > 0) {
                if (source[i] == '\n') { line++; col = 1; i++; continue; }
                if (source[i] == '/' && i + 1 < len && source[i + 1] == '*') { depth++; i += 2; col += 2; continue; }
                if (source[i] == '*' && i + 1 < len && source[i + 1] == '/') { depth--; i += 2; col += 2; continue; }
                i++;
                col++;
            }
            if (depth > 0) {
                lex_error(err, start_line, "Unterminated block comment");
                return MX_ERR_LEX;
            }
            continue;
        }

        int tline = line;
        int tcol = col;

        /* 数字 */
        if (isdigit((unsigned char)c)) {
            size_t start = i;
            while (i < len && isdigit((unsigned char)source[i])) i++;
            if (i < len && source[i] == '.' && i + 1 < len &&
                source[i + 1] != '.' && isdigit((unsigned char)source[i + 1])) {
                i++;
                while (i < len && isdigit((unsigned char)source[i])) i++;
            }
            if (i < len && (source[i] == 'e' || source[i] == 'E')) {
                size_t j = i + 1;
                if (j < len && (source[j] == '+' || source[j] == '-')) j++;
                if (j < len && isdigit((unsigned char)source[j])) {
                    j++;
                    while (j < len && isdigit((unsigned char)source[j])) j++;
                    i = j;
                }
            }
            char *raw = mx_strndup(source + start, i - start);
            Token tok;
            memset(&tok, 0, sizeof(tok));
            tok.type = TOKEN_NUMBER;
            tok.number = strtod(raw, NULL);
            tok.text = raw;
            tok.line = tline;
            tok.col = tcol;
            tokens_push(out, tok);
            col += (int)(i - start);
            continue;
        }

        /* 字符串 */
        if (c == '"' || c == CHAR_SINGLE_QUOTE) {
            char quote = c;
            i++;
            col++;
            StrBuf sb;
            sb_init(&sb);
            int closed = 0;
            while (i < len) {
                char ch = source[i];
                if (ch == quote) { closed = 1; i++; col++; break; }
                if (ch == '\\') {
                    char buf[4] = {0};
                    int used = read_escape(source, len, i, buf);
                    if (used < 0) {
                        lex_error(err, tline, "Invalid escape sequence");
                        return MX_ERR_LEX;
                    }
                    for (int k = 0; k < used && k < 3; k++) sb_putc(&sb, buf[k]);
                    i += (size_t)used + 1;
                    col += used + 1;
                    continue;
                }
                if (ch == '\n') line++;
                sb_putc(&sb, ch);
                i++;
                col++;
            }
            if (!closed) {
                lex_error(err, tline, "Unterminated string literal");
                return MX_ERR_LEX;
            }
            Token tok;
            memset(&tok, 0, sizeof(tok));
            tok.type = TOKEN_STRING;
            tok.text = mx_strndup(sb.data, sb.len);
            tok.line = tline;
            tok.col = tcol;
            tokens_push(out, tok);
            continue;
        }

        /* 模板字符串 */
        if (c == CHAR_BACKTICK) {
            i++;
            col++;
            TemplatePart *parts = NULL;
            int part_count = 0;
            int part_cap = 0;
            StrBuf text;
            sb_init(&text);
            int closed = 0;
            while (i < len) {
                char ch = source[i];
                if (ch == CHAR_BACKTICK) { closed = 1; i++; col++; break; }
                if (ch == '\\') {
                    char buf[4] = {0};
                    int used = read_escape(source, len, i, buf);
                    if (used < 0) {
                        lex_error(err, tline, "Invalid escape sequence");
                        return MX_ERR_LEX;
                    }
                    for (int k = 0; k < used && k < 3; k++) sb_putc(&text, buf[k]);
                    i += (size_t)used + 1;
                    col += used + 1;
                    continue;
                }
                if (ch == '$' && i + 1 < len && source[i + 1] == '{') {
                    TemplatePart part;
                    memset(&part, 0, sizeof(part));
                    part.type = TP_EXPR;
                    size_t start = i + 2;
                    size_t j = start;
                    int depth = 1;
                    while (j < len && depth > 0) {
                        char cj = source[j];
                        if (cj == '{') depth++;
                        else if (cj == '}') depth--;
                        else if (cj == '"' || cj == CHAR_SINGLE_QUOTE) {
                            char q = cj;
                            j++;
                            while (j < len && source[j] != q) {
                                if (source[j] == '\\') j++;
                                j++;
                            }
                        }
                        j++;
                    }
                    if (depth > 0) {
                        lex_error(err, tline, "Unterminated interpolation in template string");
                        return MX_ERR_LEX;
                    }
                    part.source = mx_strndup(source + start, j - start - 1);
                    if (text.len > 0) {
                        TemplatePart tp;
                        memset(&tp, 0, sizeof(tp));
                        tp.type = TP_TEXT;
                        tp.text = mx_strndup(text.data, text.len);
                        parts_push(&parts, &part_count, &part_cap, tp);
                        text.len = 0;
                        text.data[0] = '\0';
                    }
                    parts_push(&parts, &part_count, &part_cap, part);
                    col += (int)(j - i);
                    i = j;
                    continue;
                }
                if (ch == '\n') line++;
                sb_putc(&text, ch);
                i++;
                col++;
            }
            if (!closed) {
                lex_error(err, tline, "Unterminated template string");
                return MX_ERR_LEX;
            }
            if (text.len > 0) {
                TemplatePart tp;
                memset(&tp, 0, sizeof(tp));
                tp.type = TP_TEXT;
                tp.text = mx_strndup(text.data, text.len);
                parts_push(&parts, &part_count, &part_cap, tp);
            }
            Token tok;
            memset(&tok, 0, sizeof(tok));
            tok.type = TOKEN_TEMPLATE;
            tok.parts = parts;
            tok.part_count = part_count;
            tok.text = mx_strdup("");
            tok.line = tline;
            tok.col = tcol;
            tokens_push(out, tok);
            continue;
        }

        /* 标识符 / 关键字 */
        if (is_ident_start(c)) {
            size_t start = i;
            while (i < len && is_ident_part(source[i])) i++;
            char *word = mx_strndup(source + start, i - start);
            Token tok;
            memset(&tok, 0, sizeof(tok));
            tok.type = mx_is_keyword(word) ? TOKEN_KEYWORD : TOKEN_IDENT;
            tok.text = word;
            tok.line = tline;
            tok.col = tcol;
            tokens_push(out, tok);
            col += (int)(i - start);
            continue;
        }

        /* 运算符 */
        int matched = 0;
        size_t op_len = 0;
        for (int k = 0; OPERATORS[k]; k++) {
            size_t n = strlen(OPERATORS[k]);
            if (i + n <= len && strncmp(source + i, OPERATORS[k], n) == 0) {
                matched = 1;
                op_len = n;
                break;
            }
        }
        if (matched) {
            Token tok;
            memset(&tok, 0, sizeof(tok));
            tok.type = TOKEN_OPERATOR;
            tok.text = mx_strndup(source + i, op_len);
            tok.line = tline;
            tok.col = tcol;
            tokens_push(out, tok);
            i += op_len;
            col += (int)op_len;
            continue;
        }

        lex_error(err, line, "Unexpected character \"%c\"", c);
        return MX_ERR_LEX;
    }

    Token tok;
    memset(&tok, 0, sizeof(tok));
    tok.type = TOKEN_NEWLINE;
    tok.text = mx_strdup("\n");
    tok.line = line;
    tok.col = col;
    tokens_push(out, tok);

    memset(&tok, 0, sizeof(tok));
    tok.type = TOKEN_EOF;
    tok.text = mx_strdup("");
    tok.line = line;
    tok.col = col;
    tokens_push(out, tok);
    return MX_OK;
}
