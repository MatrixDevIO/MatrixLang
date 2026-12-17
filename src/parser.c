/* ============================================================
 * src/parser.c —— 递归下降语法分析器
 *
 * 语句以换行或分号分隔；表达式优先级自低到高：
 *   赋值 = 管道 |> 逻辑或 or  空值合并 ??  逻辑与 and
 *   相等 == !=  比较  加减  乘除模  一元  后缀(调用/下标/成员)
 * ============================================================ */
#include "mx.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    TokenList tokens;
    int pos;
    MxError *err;
    const char *filename;
} Parser;

typedef struct {
    void **items;
    int count;
    int cap;
} Vec;

static void vec_push(Vec *v, void *item) {
    if (v->count >= v->cap) {
        int next = v->cap ? v->cap * 2 : 8;
        void **grown = (void **)mx_calloc((size_t)next, sizeof(void *));
        if (v->count) memcpy(grown, v->items, (size_t)v->count * sizeof(void *));
        v->items = grown;
        v->cap = next;
    }
    v->items[v->count++] = item;
}

/* ---------------------- 基础辅助 ---------------------- */

static Token *tok_at(Parser *p) {
    if (p->pos >= p->tokens.count) return &p->tokens.items[p->tokens.count - 1];
    return &p->tokens.items[p->pos];
}

static Token *tok_at_offset(Parser *p, int offset) {
    int i = p->pos + offset;
    if (i < 0) i = 0;
    if (i >= p->tokens.count) i = p->tokens.count - 1;
    return &p->tokens.items[i];
}

static void advance(Parser *p) {
    if (p->pos < p->tokens.count - 1) p->pos++;
}

static int at_end(Parser *p) {
    return tok_at(p)->type == TOKEN_EOF;
}

static int check_op(Parser *p, const char *op) {
    Token *tok = tok_at(p);
    return tok->type == TOKEN_OPERATOR && strcmp(tok->text, op) == 0;
}

static int check_kw(Parser *p, const char *kw) {
    Token *tok = tok_at(p);
    return tok->type == TOKEN_KEYWORD && strcmp(tok->text, kw) == 0;
}

static int match_op(Parser *p, const char *op) {
    if (check_op(p, op)) {
        advance(p);
        return 1;
    }
    return 0;
}

static int match_kw(Parser *p, const char *kw) {
    if (check_kw(p, kw)) {
        advance(p);
        return 1;
    }
    return 0;
}

static void skip_newlines(Parser *p) {
    while (tok_at(p)->type == TOKEN_NEWLINE) advance(p);
}

static int parse_error(Parser *p, int line, const char *fmt, ...) {
    va_list args;
    p->err->status = MX_ERR_PARSE;
    p->err->line = line;
    va_start(args, fmt);
    vsnprintf(p->err->message, sizeof(p->err->message), fmt, args);
    va_end(args);
    return MX_ERR_PARSE;
}

static int expect_op(Parser *p, const char *op) {
    if (!check_op(p, op)) {
        return parse_error(p, tok_at(p)->line, "Expected \"%s\" but found %s", op,
                           mx_describe_token(tok_at(p)));
    }
    advance(p);
    return MX_OK;
}

static char *expect_ident(Parser *p) {
    Token *tok = tok_at(p);
    if (tok->type != TOKEN_IDENT) {
        parse_error(p, tok->line, "Expected an identifier but found %s",
                    mx_describe_token(tok));
        return NULL;
    }
    advance(p);
    return tok->text;
}

static int is_statement_end(Parser *p) {
    Token *tok = tok_at(p);
    if (tok->type == TOKEN_NEWLINE || tok->type == TOKEN_EOF) return 1;
    if (tok->type == TOKEN_OPERATOR &&
        (strcmp(tok->text, ";") == 0 || strcmp(tok->text, "}") == 0)) return 1;
    return 0;
}

static int end_statement(Parser *p) {
    if (match_op(p, ";")) return MX_OK;
    Token *tok = tok_at(p);
    if (tok->type == TOKEN_NEWLINE || tok->type == TOKEN_EOF) return MX_OK;
    if (tok->type == TOKEN_OPERATOR && strcmp(tok->text, "}") == 0) return MX_OK;
    return parse_error(p, tok->line, "Unexpected %s after statement",
                       mx_describe_token(tok));
}

/* { key: value, ... } 是映射字面量；其余 { 是代码块 */
static int brace_is_map_literal(Parser *p) {
    Token *k1 = tok_at_offset(p, 1);
    Token *k2 = tok_at_offset(p, 2);
    return (k1->type == TOKEN_IDENT || k1->type == TOKEN_STRING || k1->type == TOKEN_NUMBER) &&
           k2->type == TOKEN_OPERATOR && strcmp(k2->text, ":") == 0;
}

static Expr *new_expr(ExprType type, int line) {
    Expr *e = (Expr *)mx_calloc(1, sizeof(Expr));
    e->type = type;
    e->line = line;
    return e;
}

static Stmt *new_stmt(StmtType type, int line) {
    Stmt *s = (Stmt *)mx_calloc(1, sizeof(Stmt));
    s->type = type;
    s->line = line;
    return s;
}

/* ---------------------- 前向声明 ---------------------- */
static int parse_expression(Parser *p, Expr **out);
static int parse_statement(Parser *p, Stmt **out);
static int parse_block(Parser *p, Stmt **out);
static int parse_pattern(Parser *p, Pattern **out);
static int parse_match(Parser *p, Expr **out);

/* ---------------------- 语句 ---------------------- */

static int parse_params(Parser *p, Param ***out_params, int *out_count) {
    Vec params = {0};
    int st = expect_op(p, "(");
    if (st != MX_OK) return st;
    skip_newlines(p);
    while (!check_op(p, ")")) {
        char *name = expect_ident(p);
        if (!name) return MX_ERR_PARSE;
        Param *param = (Param *)mx_calloc(1, sizeof(Param));
        param->name = name;
        if (match_op(p, ":")) {
            Token *tok = tok_at(p);
            if (tok->type == TOKEN_IDENT ||
                (tok->type == TOKEN_KEYWORD &&
                 (strcmp(tok->text, "fn") == 0 || strcmp(tok->text, "list") == 0 ||
                  strcmp(tok->text, "map") == 0))) {
                advance(p);
                param->type_ann = tok->text;
            } else {
                return parse_error(p, tok->line, "Expected a type name but found %s",
                                   mx_describe_token(tok));
            }
        }
        if (match_op(p, "=")) {
            skip_newlines(p);
            Expr *def = NULL;
            st = parse_expression(p, &def);
            if (st != MX_OK) return st;
            param->default_value = def;
        }
        vec_push(&params, param);
        skip_newlines(p);
        if (!match_op(p, ",")) break;
        skip_newlines(p);
    }
    skip_newlines(p);
    st = expect_op(p, ")");
    if (st != MX_OK) return st;
    *out_params = (Param **)params.items;
    *out_count = params.count;
    return MX_OK;
}

static int parse_var_decl(Parser *p, Stmt **out) {
    Token *kw = tok_at(p);
    int is_const = strcmp(kw->text, "const") == 0;
    advance(p);
    char *name = expect_ident(p);
    if (!name) return MX_ERR_PARSE;
    Stmt *stmt = new_stmt(STMT_VAR, kw->line);
    stmt->name = name;
    stmt->is_const = is_const;
    if (match_op(p, ":")) {
        Token *tok = tok_at(p);
        if (tok->type == TOKEN_IDENT ||
            (tok->type == TOKEN_KEYWORD &&
             (strcmp(tok->text, "fn") == 0 || strcmp(tok->text, "list") == 0 ||
              strcmp(tok->text, "map") == 0))) {
            advance(p);
            stmt->type_ann = tok->text;
        } else {
            return parse_error(p, tok->line, "Expected a type name but found %s",
                               mx_describe_token(tok));
        }
    }
    if (match_op(p, "=")) {
        skip_newlines(p);
        Expr *init = NULL;
        int st = parse_expression(p, &init);
        if (st != MX_OK) return st;
        stmt->init = init;
    }
    int st = end_statement(p);
    if (st != MX_OK) return st;
    *out = stmt;
    return MX_OK;
}

static int parse_fn_decl(Parser *p, Stmt **out) {
    Token *kw = tok_at(p);
    advance(p);
    char *name = expect_ident(p);
    if (!name) return MX_ERR_PARSE;
    Stmt *stmt = new_stmt(STMT_FN, kw->line);
    stmt->name = name;
    int st = parse_params(p, &stmt->params, &stmt->param_count);
    if (st != MX_OK) return st;
    if (match_op(p, "->")) {
        Token *tok = tok_at(p);
        if (tok->type == TOKEN_IDENT || tok->type == TOKEN_KEYWORD) {
            advance(p);
            stmt->ret_type = tok->text;
        } else {
            return parse_error(p, tok->line, "Expected a type name but found %s",
                               mx_describe_token(tok));
        }
    }
    st = parse_block(p, &stmt->body);
    if (st != MX_OK) return st;
    *out = stmt;
    return MX_OK;
}

static int parse_class_decl(Parser *p, Stmt **out) {
    Token *kw = tok_at(p);
    advance(p);
    char *name = expect_ident(p);
    if (!name) return MX_ERR_PARSE;
    Stmt *stmt = new_stmt(STMT_CLASS, kw->line);
    stmt->name = name;

    /* 可选：class A extends B */
    {
        Token *tok = tok_at(p);
        if ((tok->type == TOKEN_KEYWORD || tok->type == TOKEN_IDENT) &&
            strcmp(tok->text, "extends") == 0) {
            advance(p);
            char *super = expect_ident(p);
            if (!super) return MX_ERR_PARSE;
            stmt->super_name = super;
        }
    }

    int st = expect_op(p, "{");
    if (st != MX_OK) return st;
    Vec fields = {0};
    Vec methods = {0};
    skip_newlines(p);
    while (!check_op(p, "}")) {
        if (at_end(p)) return parse_error(p, kw->line, "Unexpected end of input in class body");
        if (check_kw(p, "let") || check_kw(p, "const")) {
            advance(p);
            FieldDef *field = (FieldDef *)mx_calloc(1, sizeof(FieldDef));
            field->name = expect_ident(p);
            if (!field->name) return MX_ERR_PARSE;
            if (match_op(p, ":")) {
                Token *tok = tok_at(p);
                if (tok->type == TOKEN_IDENT || tok->type == TOKEN_KEYWORD) {
                    advance(p);
                    field->type_ann = tok->text;
                } else {
                    return parse_error(p, tok->line, "Expected a type name but found %s",
                                       mx_describe_token(tok));
                }
            }
            if (match_op(p, "=")) {
                skip_newlines(p);
                Expr *init = NULL;
                st = parse_expression(p, &init);
                if (st != MX_OK) return st;
                field->init = init;
            }
            vec_push(&fields, field);
        } else if (check_kw(p, "fn")) {
            advance(p);
            MethodDef *method = (MethodDef *)mx_calloc(1, sizeof(MethodDef));
            method->name = expect_ident(p);
            if (!method->name) return MX_ERR_PARSE;
            st = parse_params(p, &method->params, &method->param_count);
            if (st != MX_OK) return st;
            if (match_op(p, "->")) {
                Token *tok = tok_at(p);
                if (tok->type == TOKEN_IDENT || tok->type == TOKEN_KEYWORD) {
                    advance(p);
                    method->ret_type = tok->text;
                } else {
                    return parse_error(p, tok->line, "Expected a type name but found %s",
                                       mx_describe_token(tok));
                }
            }
            st = parse_block(p, &method->body);
            if (st != MX_OK) return st;
            vec_push(&methods, method);
        } else {
            return parse_error(p, tok_at(p)->line, "Unexpected %s in class body",
                               mx_describe_token(tok_at(p)));
        }
        match_op(p, ";");
        skip_newlines(p);
    }
    advance(p); /* } */
    stmt->fields = (FieldDef **)fields.items;
    stmt->field_count = fields.count;
    stmt->methods = (MethodDef **)methods.items;
    stmt->method_count = methods.count;
    *out = stmt;
    return MX_OK;
}

static int parse_block(Parser *p, Stmt **out) {
    Token *open = tok_at(p);
    int st = expect_op(p, "{");
    if (st != MX_OK) return st;
    Stmt *block = new_stmt(STMT_BLOCK, open->line);
    Vec stmts = {0};
    skip_newlines(p);
    while (!check_op(p, "}")) {
        if (at_end(p)) {
            return parse_error(p, open->line, "Unexpected end of input, expected \"}\"");
        }
        Stmt *stmt = NULL;
        st = parse_statement(p, &stmt);
        if (st != MX_OK) return st;
        vec_push(&stmts, stmt);
        skip_newlines(p);
    }
    advance(p); /* } */
    block->stmts = (Stmt **)stmts.items;
    block->stmt_count = stmts.count;
    *out = block;
    return MX_OK;
}

static int parse_if(Parser *p, Stmt **out) {
    Token *kw = tok_at(p);
    advance(p);
    int st = expect_op(p, "(");
    if (st != MX_OK) return st;
    skip_newlines(p);
    Expr *test = NULL;
    st = parse_expression(p, &test);
    if (st != MX_OK) return st;
    skip_newlines(p);
    st = expect_op(p, ")");
    if (st != MX_OK) return st;
    Stmt *stmt = new_stmt(STMT_IF, kw->line);
    stmt->test = test;
    st = parse_block(p, &stmt->consequent);
    if (st != MX_OK) return st;
    skip_newlines(p);
    if (check_kw(p, "else")) {
        advance(p);
        skip_newlines(p);
        if (check_kw(p, "if")) {
            Stmt *nested = NULL;
            st = parse_if(p, &nested);
            if (st != MX_OK) return st;
            stmt->alternate = nested;
        } else {
            st = parse_block(p, &stmt->alternate);
            if (st != MX_OK) return st;
        }
    }
    *out = stmt;
    return MX_OK;
}

static int parse_while(Parser *p, Stmt **out) {
    Token *kw = tok_at(p);
    advance(p);
    int st = expect_op(p, "(");
    if (st != MX_OK) return st;
    skip_newlines(p);
    Expr *test = NULL;
    st = parse_expression(p, &test);
    if (st != MX_OK) return st;
    skip_newlines(p);
    st = expect_op(p, ")");
    if (st != MX_OK) return st;
    Stmt *stmt = new_stmt(STMT_WHILE, kw->line);
    stmt->test = test;
    st = parse_block(p, &stmt->body);
    if (st != MX_OK) return st;
    *out = stmt;
    return MX_OK;
}

static int parse_for(Parser *p, Stmt **out) {
    Token *kw = tok_at(p);
    advance(p);
    Pattern *target = NULL;
    if (check_op(p, "[")) {
        int st = parse_pattern(p, &target);
        if (st != MX_OK) return st;
    } else {
        char *name = expect_ident(p);
        if (!name) return MX_ERR_PARSE;
        target = (Pattern *)mx_calloc(1, sizeof(Pattern));
        target->type = PAT_IDENT;
        target->name = name;
        target->line = kw->line;
    }
    if (!match_kw(p, "in")) {
        return parse_error(p, tok_at(p)->line, "Expected \"in\" but found %s",
                           mx_describe_token(tok_at(p)));
    }
    skip_newlines(p);
    Expr *iterable = NULL;
    int st = parse_expression(p, &iterable);
    if (st != MX_OK) return st;
    Stmt *stmt = new_stmt(STMT_FOR, kw->line);
    stmt->target = target;
    stmt->iterable = iterable;
    st = parse_block(p, &stmt->body);
    if (st != MX_OK) return st;
    *out = stmt;
    return MX_OK;
}

static int parse_try(Parser *p, Stmt **out) {
    Token *kw = tok_at(p);
    advance(p);
    Stmt *stmt = new_stmt(STMT_TRY, kw->line);
    int st = parse_block(p, &stmt->block);
    if (st != MX_OK) return st;
    skip_newlines(p);
    if (check_kw(p, "catch")) {
        advance(p);
        skip_newlines(p);
        if (match_op(p, "(")) {
            stmt->param = expect_ident(p);
            if (!stmt->param) return MX_ERR_PARSE;
            st = expect_op(p, ")");
            if (st != MX_OK) return st;
        } else if (tok_at(p)->type == TOKEN_IDENT) {
            stmt->param = expect_ident(p);
            if (!stmt->param) return MX_ERR_PARSE;
        }
        st = parse_block(p, &stmt->handler);
        if (st != MX_OK) return st;
        skip_newlines(p);
    }
    if (check_kw(p, "finally")) {
        advance(p);
        st = parse_block(p, &stmt->finalizer);
        if (st != MX_OK) return st;
    }
    *out = stmt;
    return MX_OK;
}

static int parse_import(Parser *p, Stmt **out) {
    Token *kw = tok_at(p);
    advance(p);
    Token *src = tok_at(p);
    if (src->type != TOKEN_STRING) {
        return parse_error(p, src->line, "Expected a module path string but found %s",
                           mx_describe_token(src));
    }
    advance(p);
    Stmt *stmt = new_stmt(STMT_IMPORT, kw->line);
    stmt->source = src->text;
    if (tok_at(p)->type == TOKEN_IDENT && strcmp(tok_at(p)->text, "as") == 0) {
        advance(p);
        stmt->alias = expect_ident(p);
        if (!stmt->alias) return MX_ERR_PARSE;
    }
    int st = end_statement(p);
    if (st != MX_OK) return st;
    *out = stmt;
    return MX_OK;
}

static int parse_statement(Parser *p, Stmt **out) {
    Token *tok = tok_at(p);

    if (tok->type == TOKEN_KEYWORD) {
        const char *kw = tok->text;
        if (strcmp(kw, "let") == 0 || strcmp(kw, "const") == 0) return parse_var_decl(p, out);
        if (strcmp(kw, "fn") == 0) return parse_fn_decl(p, out);
        if (strcmp(kw, "class") == 0) return parse_class_decl(p, out);
        if (strcmp(kw, "if") == 0) return parse_if(p, out);
        if (strcmp(kw, "while") == 0) return parse_while(p, out);
        if (strcmp(kw, "for") == 0) return parse_for(p, out);
        if (strcmp(kw, "try") == 0) return parse_try(p, out);
        if (strcmp(kw, "import") == 0) return parse_import(p, out);
        if (strcmp(kw, "return") == 0) {
            advance(p);
            Stmt *stmt = new_stmt(STMT_RETURN, tok->line);
            if (!is_statement_end(p)) {
                Expr *value = NULL;
                int st = parse_expression(p, &value);
                if (st != MX_OK) return st;
                stmt->value = value;
            }
            int st = end_statement(p);
            if (st != MX_OK) return st;
            *out = stmt;
            return MX_OK;
        }
        if (strcmp(kw, "break") == 0 || strcmp(kw, "continue") == 0) {
            StmtType type = strcmp(kw, "break") == 0 ? STMT_BREAK : STMT_CONTINUE;
            advance(p);
            Stmt *stmt = new_stmt(type, tok->line);
            int st = end_statement(p);
            if (st != MX_OK) return st;
            *out = stmt;
            return MX_OK;
        }
        if (strcmp(kw, "throw") == 0) {
            advance(p);
            Stmt *stmt = new_stmt(STMT_THROW, tok->line);
            Expr *value = NULL;
            int st = parse_expression(p, &value);
            if (st != MX_OK) return st;
            stmt->value = value;
            st = end_statement(p);
            if (st != MX_OK) return st;
            *out = stmt;
            return MX_OK;
        }
        if (strcmp(kw, "match") == 0) {
            Expr *expr = NULL;
            int st = parse_match(p, &expr);
            if (st != MX_OK) return st;
            Stmt *stmt = new_stmt(STMT_EXPR, tok->line);
            stmt->expr = expr;
            st = end_statement(p);
            if (st != MX_OK) return st;
            *out = stmt;
            return MX_OK;
        }
    }

    if (tok->type == TOKEN_OPERATOR && strcmp(tok->text, "{") == 0) {
        if (!brace_is_map_literal(p)) return parse_block(p, out);
    }

    Expr *expr = NULL;
    int st = parse_expression(p, &expr);
    if (st != MX_OK) return st;
    Stmt *stmt = new_stmt(STMT_EXPR, expr ? expr->line : tok->line);
    stmt->expr = expr;
    st = end_statement(p);
    if (st != MX_OK) return st;
    *out = stmt;
    return MX_OK;
}

/* ---------------------- 表达式 ---------------------- */

static int parse_args(Parser *p, Arg ***out_args, int *out_count) {
    Vec args = {0};
    int st = expect_op(p, "(");
    if (st != MX_OK) return st;
    skip_newlines(p);
    while (!check_op(p, ")")) {
        Arg *arg = (Arg *)mx_calloc(1, sizeof(Arg));
        Token *tok = tok_at(p);
        Token *after = tok_at_offset(p, 1);
        if (tok->type == TOKEN_IDENT && after->type == TOKEN_OPERATOR &&
            strcmp(after->text, ":") == 0) {
            advance(p);
            advance(p);
            skip_newlines(p);
            arg->name = tok->text;
            Expr *value = NULL;
            st = parse_expression(p, &value);
            if (st != MX_OK) return st;
            arg->value = value;
        } else {
            Expr *value = NULL;
            st = parse_expression(p, &value);
            if (st != MX_OK) return st;
            arg->value = value;
        }
        vec_push(&args, arg);
        skip_newlines(p);
        if (!match_op(p, ",")) break;
        skip_newlines(p);
    }
    skip_newlines(p);
    st = expect_op(p, ")");
    if (st != MX_OK) return st;
    *out_args = (Arg **)args.items;
    *out_count = args.count;
    return MX_OK;
}

static int parse_list_literal(Parser *p, Expr **out) {
    Token *open = tok_at(p);
    advance(p);
    Vec items = {0};
    skip_newlines(p);
    while (!check_op(p, "]")) {
        Expr *item = NULL;
        int st = parse_expression(p, &item);
        if (st != MX_OK) return st;
        vec_push(&items, item);
        skip_newlines(p);
        if (!match_op(p, ",")) break;
        skip_newlines(p);
    }
    skip_newlines(p);
    int st = expect_op(p, "]");
    if (st != MX_OK) return st;
    Expr *e = new_expr(EXPR_LIST, open->line);
    e->items = (Expr **)items.items;
    e->item_count = items.count;
    *out = e;
    return MX_OK;
}

static int parse_map_literal(Parser *p, Expr **out) {
    Token *open = tok_at(p);
    advance(p);
    Vec keys = {0};
    Vec values = {0};
    skip_newlines(p);
    while (!check_op(p, "}")) {
        Token *key = tok_at(p);
        char *name = NULL;
        if (key->type == TOKEN_IDENT) {
            name = key->text;
        } else if (key->type == TOKEN_STRING) {
            name = key->text;
        } else if (key->type == TOKEN_NUMBER) {
            name = mx_strdup(key->text);
        } else {
            return parse_error(p, key->line, "Invalid map key %s", mx_describe_token(key));
        }
        advance(p);
        int st = expect_op(p, ":");
        if (st != MX_OK) return st;
        skip_newlines(p);
        Expr *value = NULL;
        st = parse_expression(p, &value);
        if (st != MX_OK) return st;
        vec_push(&keys, name);
        vec_push(&values, value);
        skip_newlines(p);
        if (!match_op(p, ",")) break;
        skip_newlines(p);
    }
    skip_newlines(p);
    int st = expect_op(p, "}");
    if (st != MX_OK) return st;
    Expr *e = new_expr(EXPR_MAP, open->line);
    e->map_keys = (char **)keys.items;
    e->map_values = (Expr **)values.items;
    e->map_count = keys.count;
    *out = e;
    return MX_OK;
}

static int parse_lambda(Parser *p, Expr **out) {
    Token *open = tok_at(p);
    advance(p); /* | */
    Vec params = {0};
    skip_newlines(p);
    while (!check_op(p, "|")) {
        char *name = expect_ident(p);
        if (!name) return MX_ERR_PARSE;
        Param *param = (Param *)mx_calloc(1, sizeof(Param));
        param->name = name;
        if (match_op(p, ":")) {
            Token *tok = tok_at(p);
            if (tok->type == TOKEN_IDENT || tok->type == TOKEN_KEYWORD) {
                advance(p);
                param->type_ann = tok->text;
            } else {
                return parse_error(p, tok->line, "Expected a type name but found %s",
                                   mx_describe_token(tok));
            }
        }
        vec_push(&params, param);
        skip_newlines(p);
        if (!match_op(p, ",")) break;
        skip_newlines(p);
    }
    int st = expect_op(p, "|");
    if (st != MX_OK) return st;
    skip_newlines(p);
    Expr *e = new_expr(EXPR_LAMBDA, open->line);
    e->params = (Param **)params.items;
    e->param_count = params.count;
    if (check_op(p, "{") && !brace_is_map_literal(p)) {
        Stmt *block = NULL;
        st = parse_block(p, &block);
        if (st != MX_OK) return st;
        e->body_block = block;
        e->is_block = 1;
    } else {
        Expr *body = NULL;
        st = parse_expression(p, &body);
        if (st != MX_OK) return st;
        e->body_expr = body;
        e->is_block = 0;
    }
    *out = e;
    return MX_OK;
}

static int parse_match(Parser *p, Expr **out) {
    Token *kw = tok_at(p);
    advance(p);
    Expr *subject = NULL;
    int st = parse_expression(p, &subject);
    if (st != MX_OK) return st;
    skip_newlines(p);
    st = expect_op(p, "{");
    if (st != MX_OK) return st;
    Vec cases = {0};
    skip_newlines(p);
    while (!check_op(p, "}")) {
        if (at_end(p)) return parse_error(p, kw->line, "Unexpected end of input in match block");
        Pattern *pattern = NULL;
        st = parse_pattern(p, &pattern);
        if (st != MX_OK) return st;
        skip_newlines(p);
        Expr *guard = NULL;
        if (check_kw(p, "if")) {
            advance(p);
            skip_newlines(p);
            st = parse_expression(p, &guard);
            if (st != MX_OK) return st;
            skip_newlines(p);
        }
        st = expect_op(p, "=>");
        if (st != MX_OK) return st;
        skip_newlines(p);
        MatchCase *branch = (MatchCase *)mx_calloc(1, sizeof(MatchCase));
        branch->pattern = pattern;
        branch->guard = guard;
        if (check_op(p, "{")) {
            Stmt *block = NULL;
            st = parse_block(p, &block);
            if (st != MX_OK) return st;
            branch->block = block;
            branch->is_block = 1;
        } else {
            Expr *body = NULL;
            st = parse_expression(p, &body);
            if (st != MX_OK) return st;
            branch->body = body;
            branch->is_block = 0;
        }
        vec_push(&cases, branch);
        skip_newlines(p);
        match_op(p, ",");
        skip_newlines(p);
    }
    st = expect_op(p, "}");
    if (st != MX_OK) return st;
    Expr *e = new_expr(EXPR_MATCH, kw->line);
    e->left = subject;
    e->case_count = cases.count;
    e->cases = (MatchCase *)mx_calloc((size_t)(cases.count > 0 ? cases.count : 1), sizeof(MatchCase));
    for (int i = 0; i < cases.count; i++) {
        e->cases[i] = *(MatchCase *)cases.items[i];
    }
    *out = e;
    return MX_OK;
}

static int parse_primary(Parser *p, Expr **out) {
    Token *tok = tok_at(p);

    switch (tok->type) {
        case TOKEN_NUMBER: {
            advance(p);
            Expr *e = new_expr(EXPR_NUMBER, tok->line);
            e->number = tok->number;
            *out = e;
            return MX_OK;
        }
        case TOKEN_STRING: {
            advance(p);
            Expr *e = new_expr(EXPR_STRING, tok->line);
            e->string = tok->text;
            *out = e;
            return MX_OK;
        }
        case TOKEN_TEMPLATE: {
            advance(p);
            Expr *e = new_expr(EXPR_TEMPLATE, tok->line);
            e->parts = tok->parts;
            e->part_count = tok->part_count;
            e->part_exprs = (Expr **)mx_calloc((size_t)(tok->part_count > 0 ? tok->part_count : 1),
                                              sizeof(Expr *));
            for (int i = 0; i < tok->part_count; i++) {
                if (tok->parts[i].type != TP_EXPR) continue;
                Expr *sub = NULL;
                int st = mx_parse_expression_source(tok->parts[i].source, p->filename,
                                                    tok->line, &sub, p->err);
                if (st != MX_OK) return st;
                e->part_exprs[i] = sub;
            }
            *out = e;
            return MX_OK;
        }
        case TOKEN_IDENT: {
            advance(p);
            Expr *e = new_expr(EXPR_IDENT, tok->line);
            e->string = tok->text;
            *out = e;
            return MX_OK;
        }
        case TOKEN_KEYWORD: {
            if (strcmp(tok->text, "true") == 0 || strcmp(tok->text, "false") == 0) {
                advance(p);
                Expr *e = new_expr(EXPR_BOOL, tok->line);
                e->boolean = strcmp(tok->text, "true") == 0;
                *out = e;
                return MX_OK;
            }
            if (strcmp(tok->text, "null") == 0) {
                advance(p);
                *out = new_expr(EXPR_NIL, tok->line);
                return MX_OK;
            }
            if (strcmp(tok->text, "this") == 0) {
                advance(p);
                *out = new_expr(EXPR_THIS, tok->line);
                return MX_OK;
            }
            if (strcmp(tok->text, "super") == 0) {
                advance(p);
                *out = new_expr(EXPR_SUPER, tok->line);
                return MX_OK;
            }
            if (strcmp(tok->text, "new") == 0) {
                advance(p);
                char *name = expect_ident(p);
                if (!name) return MX_ERR_PARSE;
                Expr *e = new_expr(EXPR_NEW, tok->line);
                e->class_name = name;
                int st = parse_args(p, &e->args, &e->arg_count);
                if (st != MX_OK) return st;
                *out = e;
                return MX_OK;
            }
            if (strcmp(tok->text, "match") == 0) return parse_match(p, out);
            if (strcmp(tok->text, "fn") == 0) {
                advance(p);
                Expr *e = new_expr(EXPR_LAMBDA, tok->line);
                int st = parse_params(p, &e->params, &e->param_count);
                if (st != MX_OK) return st;
                if (match_op(p, "->")) {
                    Token *rt = tok_at(p);
                    if (rt->type == TOKEN_IDENT || rt->type == TOKEN_KEYWORD) {
                        advance(p);
                        e->ret_type = rt->text;
                    } else {
                        return parse_error(p, rt->line, "Expected a type name but found %s",
                                           mx_describe_token(rt));
                    }
                }
                Stmt *block = NULL;
                st = parse_block(p, &block);
                if (st != MX_OK) return st;
                e->body_block = block;
                e->is_block = 1;
                *out = e;
                return MX_OK;
            }
            break;
        }
        case TOKEN_OPERATOR: {
            if (strcmp(tok->text, "(") == 0) {
                advance(p);
                skip_newlines(p);
                Expr *inner = NULL;
                int st = parse_expression(p, &inner);
                if (st != MX_OK) return st;
                skip_newlines(p);
                st = expect_op(p, ")");
                if (st != MX_OK) return st;
                Expr *e = new_expr(EXPR_GROUP, tok->line);
                e->left = inner;
                *out = e;
                return MX_OK;
            }
            if (strcmp(tok->text, "[") == 0) return parse_list_literal(p, out);
            if (strcmp(tok->text, "{") == 0) return parse_map_literal(p, out);
            if (strcmp(tok->text, "|") == 0) return parse_lambda(p, out);
            break;
        }
        default:
            break;
    }

    return parse_error(p, tok->line, "Unexpected %s", mx_describe_token(tok));
}

static int parse_postfix(Parser *p, Expr **out) {
    Expr *expr = NULL;
    int st = parse_primary(p, &expr);
    if (st != MX_OK) return st;
    for (;;) {
        Token *tok = tok_at(p);
        if (tok->type == TOKEN_OPERATOR && strcmp(tok->text, "(") == 0) {
            Expr *call = new_expr(EXPR_CALL, tok->line);
            call->callee = expr;
            st = parse_args(p, &call->args, &call->arg_count);
            if (st != MX_OK) return st;
            expr = call;
            continue;
        }
        if (tok->type == TOKEN_OPERATOR && strcmp(tok->text, "[") == 0) {
            advance(p);
            skip_newlines(p);
            Expr *index = NULL;
            st = parse_expression(p, &index);
            if (st != MX_OK) return st;
            skip_newlines(p);
            st = expect_op(p, "]");
            if (st != MX_OK) return st;
            Expr *node = new_expr(EXPR_INDEX, tok->line);
            node->object = expr;
            node->index = index;
            expr = node;
            continue;
        }
        if (tok->type == TOKEN_OPERATOR &&
            (strcmp(tok->text, ".") == 0 || strcmp(tok->text, "?.") == 0)) {
            int optional = strcmp(tok->text, "?.") == 0;
            advance(p);
            skip_newlines(p);
            char *name = expect_ident(p);
            if (!name) return MX_ERR_PARSE;
            Expr *node = new_expr(EXPR_MEMBER, tok->line);
            node->object = expr;
            node->name = name;
            node->optional = optional;
            expr = node;
            continue;
        }
        break;
    }
    *out = expr;
    return MX_OK;
}

static int parse_unary(Parser *p, Expr **out) {
    Token *tok = tok_at(p);
    if (tok->type == TOKEN_OPERATOR &&
        (strcmp(tok->text, "-") == 0 || strcmp(tok->text, "!") == 0)) {
        advance(p);
        Expr *arg = NULL;
        int st = parse_unary(p, &arg);
        if (st != MX_OK) return st;
        Expr *e = new_expr(EXPR_UNARY, tok->line);
        e->op = tok->text[0];
        e->left = arg;
        *out = e;
        return MX_OK;
    }
    if (tok->type == TOKEN_KEYWORD && strcmp(tok->text, "not") == 0) {
        advance(p);
        Expr *arg = NULL;
        int st = parse_unary(p, &arg);
        if (st != MX_OK) return st;
        Expr *e = new_expr(EXPR_UNARY, tok->line);
        e->op = '!';
        e->left = arg;
        *out = e;
        return MX_OK;
    }
    return parse_postfix(p, out);
}

typedef int (*BinaryParser)(Parser *p, Expr **out);

static int parse_multiplicative(Parser *p, Expr **out) {
    Expr *left = NULL;
    int st = parse_unary(p, &left);
    if (st != MX_OK) return st;
    for (;;) {
        Token *tok = tok_at(p);
        if (tok->type != TOKEN_OPERATOR) break;
        if (strcmp(tok->text, "*") != 0 && strcmp(tok->text, "/") != 0 &&
            strcmp(tok->text, "%") != 0) break;
        advance(p);
        skip_newlines(p);
        Expr *right = NULL;
        st = parse_unary(p, &right);
        if (st != MX_OK) return st;
        Expr *e = new_expr(EXPR_BINARY, tok->line);
        e->binop = tok->text;
        e->left = left;
        e->right = right;
        left = e;
    }
    *out = left;
    return MX_OK;
}

static int parse_additive(Parser *p, Expr **out) {
    Expr *left = NULL;
    int st = parse_multiplicative(p, &left);
    if (st != MX_OK) return st;
    for (;;) {
        Token *tok = tok_at(p);
        if (tok->type != TOKEN_OPERATOR) break;
        if (strcmp(tok->text, "+") != 0 && strcmp(tok->text, "-") != 0) break;
        advance(p);
        skip_newlines(p);
        Expr *right = NULL;
        st = parse_multiplicative(p, &right);
        if (st != MX_OK) return st;
        Expr *e = new_expr(EXPR_BINARY, tok->line);
        e->binop = tok->text;
        e->left = left;
        e->right = right;
        left = e;
    }
    *out = left;
    return MX_OK;
}

static int parse_comparison(Parser *p, Expr **out) {
    Expr *left = NULL;
    int st = parse_additive(p, &left);
    if (st != MX_OK) return st;
    for (;;) {
        Token *tok = tok_at(p);
        if (tok->type != TOKEN_OPERATOR) break;
        if (strcmp(tok->text, "<") != 0 && strcmp(tok->text, "<=") != 0 &&
            strcmp(tok->text, ">") != 0 && strcmp(tok->text, ">=") != 0) break;
        advance(p);
        skip_newlines(p);
        Expr *right = NULL;
        st = parse_additive(p, &right);
        if (st != MX_OK) return st;
        Expr *e = new_expr(EXPR_BINARY, tok->line);
        e->binop = tok->text;
        e->left = left;
        e->right = right;
        left = e;
    }
    *out = left;
    return MX_OK;
}

static int parse_equality(Parser *p, Expr **out) {
    Expr *left = NULL;
    int st = parse_comparison(p, &left);
    if (st != MX_OK) return st;
    for (;;) {
        Token *tok = tok_at(p);
        if (tok->type != TOKEN_OPERATOR) break;
        if (strcmp(tok->text, "==") != 0 && strcmp(tok->text, "!=") != 0) break;
        advance(p);
        skip_newlines(p);
        Expr *right = NULL;
        st = parse_comparison(p, &right);
        if (st != MX_OK) return st;
        Expr *e = new_expr(EXPR_BINARY, tok->line);
        e->binop = tok->text;
        e->left = left;
        e->right = right;
        left = e;
    }
    *out = left;
    return MX_OK;
}

static int parse_and(Parser *p, Expr **out) {
    Expr *left = NULL;
    int st = parse_equality(p, &left);
    if (st != MX_OK) return st;
    for (;;) {
        Token *tok = tok_at(p);
        int is_and = (tok->type == TOKEN_KEYWORD && strcmp(tok->text, "and") == 0) ||
                     (tok->type == TOKEN_OPERATOR && strcmp(tok->text, "&&") == 0);
        if (!is_and) break;
        advance(p);
        skip_newlines(p);
        Expr *right = NULL;
        st = parse_equality(p, &right);
        if (st != MX_OK) return st;
        Expr *e = new_expr(EXPR_LOGICAL, tok->line);
        e->binop = "and";
        e->left = left;
        e->right = right;
        left = e;
    }
    *out = left;
    return MX_OK;
}

static int parse_nullish(Parser *p, Expr **out) {
    Expr *left = NULL;
    int st = parse_and(p, &left);
    if (st != MX_OK) return st;
    for (;;) {
        Token *tok = tok_at(p);
        if (tok->type != TOKEN_OPERATOR || strcmp(tok->text, "??") != 0) break;
        advance(p);
        skip_newlines(p);
        Expr *right = NULL;
        st = parse_and(p, &right);
        if (st != MX_OK) return st;
        Expr *e = new_expr(EXPR_NULLISH, tok->line);
        e->left = left;
        e->right = right;
        left = e;
    }
    *out = left;
    return MX_OK;
}

static int parse_or(Parser *p, Expr **out) {
    Expr *left = NULL;
    int st = parse_nullish(p, &left);
    if (st != MX_OK) return st;
    for (;;) {
        Token *tok = tok_at(p);
        int is_or = (tok->type == TOKEN_KEYWORD && strcmp(tok->text, "or") == 0) ||
                    (tok->type == TOKEN_OPERATOR && strcmp(tok->text, "||") == 0);
        if (!is_or) break;
        advance(p);
        skip_newlines(p);
        Expr *right = NULL;
        st = parse_nullish(p, &right);
        if (st != MX_OK) return st;
        Expr *e = new_expr(EXPR_LOGICAL, tok->line);
        e->binop = "or";
        e->left = left;
        e->right = right;
        left = e;
    }
    *out = left;
    return MX_OK;
}

static int parse_pipe(Parser *p, Expr **out) {
    Expr *left = NULL;
    int st = parse_or(p, &left);
    if (st != MX_OK) return st;
    for (;;) {
        Token *tok = tok_at(p);
        if (tok->type == TOKEN_NEWLINE) {
            /* 允许把管道运算符放在下一行 */
            int saved = p->pos;
            skip_newlines(p);
            if (!check_op(p, "|>")) {
                p->pos = saved;
                break;
            }
            tok = tok_at(p);
        }
        if (tok->type != TOKEN_OPERATOR || strcmp(tok->text, "|>") != 0) break;
        advance(p);
        skip_newlines(p);
        Expr *right = NULL;
        st = parse_postfix(p, &right);
        if (st != MX_OK) return st;
        Expr *e = new_expr(EXPR_PIPE, tok->line);
        e->left = left;
        e->right = right;
        left = e;
    }
    *out = left;
    return MX_OK;
}

static int is_assign_target(Expr *e) {
    return e && (e->type == EXPR_IDENT || e->type == EXPR_INDEX || e->type == EXPR_MEMBER);
}

static int parse_expression(Parser *p, Expr **out) {
    Expr *left = NULL;
    int st = parse_pipe(p, &left);
    if (st != MX_OK) return st;
    Token *tok = tok_at(p);
    if (tok->type == TOKEN_OPERATOR) {
        const char *op = tok->text;
        if (strcmp(op, "=") == 0 || strcmp(op, "+=") == 0 || strcmp(op, "-=") == 0 ||
            strcmp(op, "*=") == 0 || strcmp(op, "/=") == 0 || strcmp(op, "%=") == 0) {
            advance(p);
            skip_newlines(p);
            Expr *value = NULL;
            st = parse_expression(p, &value);
            if (st != MX_OK) return st;
            if (!is_assign_target(left)) {
                return parse_error(p, tok->line, "Invalid assignment target");
            }
            Expr *e = new_expr(EXPR_ASSIGN, tok->line);
            e->target = left;
            e->assign_op = op;
            e->assign_value = value;
            *out = e;
            return MX_OK;
        }
    }
    *out = left;
    return MX_OK;
}

/* ---------------------- 模式 ---------------------- */

static int parse_primary_pattern(Parser *p, Pattern **out) {
    Token *tok = tok_at(p);

    if (tok->type == TOKEN_IDENT) {
        advance(p);
        if (strcmp(tok->text, "_") == 0) {
            Pattern *pat = (Pattern *)mx_calloc(1, sizeof(Pattern));
            pat->type = PAT_WILDCARD;
            pat->line = tok->line;
            *out = pat;
            return MX_OK;
        }
        if (tok->text[0] >= 'A' && tok->text[0] <= 'Z') {
            Pattern *pat = (Pattern *)mx_calloc(1, sizeof(Pattern));
            pat->type = PAT_CLASS;
            pat->name = tok->text;
            pat->line = tok->line;
            if (check_op(p, "(")) {
                advance(p);
                Vec fields = {0};
                int st;
                skip_newlines(p);
                while (!check_op(p, ")")) {
                    Pattern *sub = NULL;
                    int st = parse_pattern(p, &sub);
                    if (st != MX_OK) return st;
                    vec_push(&fields, sub);
                    skip_newlines(p);
                    if (!match_op(p, ",")) break;
                    skip_newlines(p);
                }
                skip_newlines(p);
                st = expect_op(p, ")");
                if (st != MX_OK) return st;
                pat->fields = (Pattern **)fields.items;
                pat->field_count = fields.count;
                pat->has_fields = 1;
            }
            *out = pat;
            return MX_OK;
        }
        Pattern *pat = (Pattern *)mx_calloc(1, sizeof(Pattern));
        pat->type = PAT_IDENT;
        pat->name = tok->text;
        pat->line = tok->line;
        *out = pat;
        return MX_OK;
    }

    if (tok->type == TOKEN_NUMBER) {
        advance(p);
        Pattern *pat = (Pattern *)mx_calloc(1, sizeof(Pattern));
        pat->type = PAT_LITERAL;
        pat->literal = mx_number(tok->number);
        pat->line = tok->line;
        *out = pat;
        return MX_OK;
    }
    if (tok->type == TOKEN_STRING) {
        advance(p);
        Pattern *pat = (Pattern *)mx_calloc(1, sizeof(Pattern));
        pat->type = PAT_LITERAL;
        pat->literal = mx_string(tok->text);
        pat->line = tok->line;
        *out = pat;
        return MX_OK;
    }
    if (tok->type == TOKEN_KEYWORD) {
        if (strcmp(tok->text, "true") == 0 || strcmp(tok->text, "false") == 0) {
            advance(p);
            Pattern *pat = (Pattern *)mx_calloc(1, sizeof(Pattern));
            pat->type = PAT_LITERAL;
            pat->literal = mx_bool(strcmp(tok->text, "true") == 0);
            pat->line = tok->line;
            *out = pat;
            return MX_OK;
        }
        if (strcmp(tok->text, "null") == 0) {
            advance(p);
            Pattern *pat = (Pattern *)mx_calloc(1, sizeof(Pattern));
            pat->type = PAT_LITERAL;
            pat->literal = mx_nil();
            pat->line = tok->line;
            *out = pat;
            return MX_OK;
        }
    }
    if (tok->type == TOKEN_OPERATOR && strcmp(tok->text, "[") == 0) {
        advance(p);
        Vec items = {0};
        skip_newlines(p);
        while (!check_op(p, "]")) {
            Pattern *sub = NULL;
            int st = parse_pattern(p, &sub);
            if (st != MX_OK) return st;
            vec_push(&items, sub);
            skip_newlines(p);
            if (!match_op(p, ",")) break;
            skip_newlines(p);
        }
        skip_newlines(p);
        int st = expect_op(p, "]");
        if (st != MX_OK) return st;
        Pattern *pat = (Pattern *)mx_calloc(1, sizeof(Pattern));
        pat->type = PAT_LIST;
        pat->items = (Pattern **)items.items;
        pat->item_count = items.count;
        pat->line = tok->line;
        *out = pat;
        return MX_OK;
    }
    if (tok->type == TOKEN_OPERATOR && strcmp(tok->text, "{") == 0) {
        advance(p);
        Vec entries = {0};
        skip_newlines(p);
        while (!check_op(p, "}")) {
            Token *key = tok_at(p);
            char *name = NULL;
            if (key->type == TOKEN_IDENT) name = key->text;
            else if (key->type == TOKEN_STRING) name = key->text;
            else return parse_error(p, key->line, "Invalid map pattern key %s",
                                    mx_describe_token(key));
            advance(p);
            int st = expect_op(p, ":");
            if (st != MX_OK) return st;
            skip_newlines(p);
            Pattern *sub = NULL;
            st = parse_pattern(p, &sub);
            if (st != MX_OK) return st;
            MapPatternEntry *entry = (MapPatternEntry *)mx_calloc(1, sizeof(MapPatternEntry));
            entry->key = name;
            entry->pattern = sub;
            vec_push(&entries, entry);
            skip_newlines(p);
            if (!match_op(p, ",")) break;
            skip_newlines(p);
        }
        skip_newlines(p);
        int st = expect_op(p, "}");
        if (st != MX_OK) return st;
        Pattern *pat = (Pattern *)mx_calloc(1, sizeof(Pattern));
        pat->type = PAT_MAP;
        pat->map_count = entries.count;
        pat->map_entries = (MapPatternEntry *)mx_calloc(
            (size_t)(entries.count > 0 ? entries.count : 1), sizeof(MapPatternEntry));
        for (int i = 0; i < entries.count; i++) {
            pat->map_entries[i] = *(MapPatternEntry *)entries.items[i];
        }
        pat->line = tok->line;
        *out = pat;
        return MX_OK;
    }

    return parse_error(p, tok->line, "Invalid pattern %s", mx_describe_token(tok));
}

static int parse_pattern(Parser *p, Pattern **out) {
    Pattern *first = NULL;
    int st = parse_primary_pattern(p, &first);
    if (st != MX_OK) return st;
    Pattern *result = first;
    while (check_op(p, "|")) {
        Token *op = tok_at(p);
        advance(p);
        skip_newlines(p);
        Pattern *alt = NULL;
        st = parse_primary_pattern(p, &alt);
        if (st != MX_OK) return st;
        Pattern *node = (Pattern *)mx_calloc(1, sizeof(Pattern));
        node->type = PAT_ALT;
        node->line = op->line;
        Vec alts = {0};
        if (result->type == PAT_ALT) {
            for (int i = 0; i < result->alt_count; i++) vec_push(&alts, result->alternatives[i]);
        } else {
            vec_push(&alts, result);
        }
        vec_push(&alts, alt);
        node->alternatives = (Pattern **)alts.items;
        node->alt_count = alts.count;
        result = node;
    }
    *out = result;
    return MX_OK;
}

/* ---------------------- 入口 ---------------------- */

int mx_parse(const char *source, const char *filename, Program *out, MxError *err) {
    TokenList tokens;
    int st = mx_tokenize(source, filename, &tokens, err);
    if (st != MX_OK) return st;

    Parser p;
    memset(&p, 0, sizeof(p));
    p.tokens = tokens;
    p.pos = 0;
    p.err = err;
    p.filename = filename;

    Vec stmts = {0};
    skip_newlines(&p);
    while (!at_end(&p)) {
        Stmt *stmt = NULL;
        st = parse_statement(&p, &stmt);
        if (st != MX_OK) return st;
        vec_push(&stmts, stmt);
        skip_newlines(&p);
    }
    out->body = (Stmt **)stmts.items;
    out->count = stmts.count;
    return MX_OK;
}

int mx_parse_expression_source(const char *source, const char *filename, int line,
                               Expr **out, MxError *err) {
    TokenList tokens;
    int st = mx_tokenize(source, filename, &tokens, err);
    if (st != MX_OK) return st;
    for (int i = 0; i < tokens.count; i++) {
        tokens.items[i].line += line - 1;
    }

    Parser p;
    memset(&p, 0, sizeof(p));
    p.tokens = tokens;
    p.pos = 0;
    p.err = err;
    p.filename = filename;

    Expr *expr = NULL;
    st = parse_expression(&p, &expr);
    if (st != MX_OK) return st;
    skip_newlines(&p);
    if (!at_end(&p)) {
        return parse_error(&p, tok_at(&p)->line, "Unexpected %s in expression",
                           mx_describe_token(tok_at(&p)));
    }
    *out = expr;
    return MX_OK;
}
