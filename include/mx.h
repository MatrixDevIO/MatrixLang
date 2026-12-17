/* ============================================================
 * MatrixLang —— 一门多范式（脚本 + 函数式）编程语言
 * include/mx.h —— 值模型、token、AST、作用域与解释器公共接口
 * ============================================================ */
#ifndef MATRIXLANG_H
#define MATRIXLANG_H

#include <stddef.h>
#include <stdio.h>

/* ---------------------- 前置声明 ---------------------- */
typedef struct Expr Expr;
typedef struct Stmt Stmt;
typedef struct Param Param;
typedef struct Pattern Pattern;
typedef struct Env Env;
typedef struct Interp Interp;
typedef struct ModuleEntry ModuleEntry;

/* ---------------------- 状态码 ---------------------- */
typedef enum {
    MX_OK = 0,
    MX_ERR_LEX,
    MX_ERR_PARSE,
    MX_ERR_RUNTIME,
    MX_ERR_THROW,
    MX_FLOW_RETURN,
    MX_FLOW_BREAK,
    MX_FLOW_CONTINUE
} MxStatus;

/* ---------------------- 值模型 ---------------------- */
typedef enum {
    VAL_NIL, VAL_BOOL, VAL_NUMBER, VAL_STRING,
    VAL_LIST, VAL_MAP, VAL_MATRIX, VAL_FUNCTION, VAL_CLASS, VAL_INSTANCE
} ValueType;

typedef struct Obj Obj;

typedef struct Value {
    ValueType type;
    union {
        int boolean;
        double number;
        Obj *obj;
    } as;
} Value;

typedef enum {
    OBJ_STRING, OBJ_LIST, OBJ_MAP, OBJ_MATRIX,
    OBJ_FUNCTION, OBJ_CLASS, OBJ_INSTANCE
} ObjType;

struct Obj { ObjType type; };

typedef struct {
    ObjType type;
    size_t length;
    char *chars;
} StringObj;

typedef struct {
    ObjType type;
    int count;
    int capacity;
    Value *items;
} ListObj;

typedef struct { char *key; Value value; } MapEntry;

typedef struct {
    ObjType type;
    int count;
    int capacity;
    MapEntry *entries;
} MapObj;

typedef struct {
    ObjType type;
    int rows;
    int cols;
    double *data;
} MatrixObj;

/* 原生函数：self 为方法接收者（无接收者时为 NIL） */
typedef int (*NativeFn)(Interp *interp, int argc, Value *args, Value self, Value *out);

typedef struct {
    ObjType type;
    char *name;
    int is_native;
    NativeFn native;
    Param **params;
    int param_count;
    Stmt *body;      /* 函数体（块） */
    Expr *expr_body; /* lambda 的表达式体 */
    int is_block;
    Env *closure;
    char *ret_type;
} FunctionObj;

typedef struct { char *name; Expr *init; char *type_ann; } FieldDef;

typedef struct {
    char *name;
    Param **params;
    int param_count;
    Stmt *body;
    char *ret_type;
} MethodDef;

typedef struct {
    ObjType type;
    char *name;
    FieldDef **fields;
    int field_count;
    FunctionObj **methods;
    int method_count;
    Env *env;
} ClassObj;

typedef struct {
    ObjType type;
    ClassObj *klass;
    int count;
    Value *fields;
} InstanceObj;

/* ---------------------- 错误信息 ---------------------- */
typedef struct {
    MxStatus status;
    char message[512];
    int line;
    Value value; /* MX_ERR_THROW 时是被抛出的值 */
} MxError;

/* ---------------------- 动态字符串 ---------------------- */
typedef struct { char *data; size_t len; size_t cap; } StrBuf;

/* ---------------------- 分配器（进程退出统一回收） ---------------------- */
void *mx_alloc(size_t size);
void *mx_calloc(size_t count, size_t size);
char *mx_strdup(const char *s);
char *mx_strndup(const char *s, size_t n);
void mx_runtime_shutdown(void);

/* ---------------------- 字符串缓冲 ---------------------- */
void sb_init(StrBuf *sb);
void sb_free(StrBuf *sb);
void sb_putc(StrBuf *sb, char c);
void sb_puts(StrBuf *sb, const char *s);
void sb_printf(StrBuf *sb, const char *fmt, ...);

/* ---------------------- 值操作 ---------------------- */
Value mx_nil(void);
Value mx_bool(int b);
Value mx_number(double n);
Value mx_string(const char *s);
Value mx_string_n(const char *s, size_t len);
Value mx_new_list(void);
Value mx_new_map(void);
Value mx_new_matrix(int rows, int cols);
Value mx_error_value(const char *message, const char *name, int line);

const char *mx_type_name(Value v);
int mx_truthy(Value v);
int mx_equals(Value a, Value b);
void mx_to_string(Value v, StrBuf *sb); /* 显示形式 */
void mx_repr(Value v, StrBuf *sb);     /* 字符串带引号 */

/* 列表 */
void mx_list_push(Value list, Value item);
int mx_list_get(Value list, int index, Value *out);
void mx_list_set(Value list, int index, Value item);

/* 映射（保持插入顺序） */
Value mx_map_get(Value map, const char *key);
void mx_map_set(Value map, const char *key, Value value);
int mx_map_has(Value map, const char *key);
void mx_map_remove(Value map, const char *key);

/* 矩阵 */
double mx_matrix_get(Value m, int r, int c);
void mx_matrix_set(Value m, int r, int c, double v);
Value mx_matrix_add(Value a, Value b);
Value mx_matrix_mul(Value a, Value b);
Value mx_matrix_transpose(Value m);

/* ---------------------- 词法 ---------------------- */
typedef enum { TP_TEXT, TP_EXPR } TemplatePartType;

typedef struct {
    TemplatePartType type;
    char *text;   /* TP_TEXT 文本 */
    char *source; /* TP_EXPR 表达式源码 */
} TemplatePart;

typedef enum {
    TOKEN_NUMBER, TOKEN_STRING, TOKEN_TEMPLATE, TOKEN_IDENT,
    TOKEN_KEYWORD, TOKEN_OPERATOR, TOKEN_NEWLINE, TOKEN_EOF
} TokenType;

typedef struct {
    TokenType type;
    char *text;
    double number;
    TemplatePart *parts;
    int part_count;
    int line;
    int col;
} Token;

typedef struct { Token *items; int count; int capacity; } TokenList;

int mx_tokenize(const char *source, const char *filename, TokenList *out, MxError *err);
const char *mx_describe_token(const Token *tok);
int mx_is_keyword(const char *word);

/* ---------------------- AST ---------------------- */
typedef enum {
    EXPR_NIL, EXPR_BOOL, EXPR_NUMBER, EXPR_STRING, EXPR_TEMPLATE, EXPR_IDENT,
    EXPR_LIST, EXPR_MAP, EXPR_UNARY, EXPR_BINARY, EXPR_LOGICAL, EXPR_NULLISH,
    EXPR_PIPE, EXPR_ASSIGN, EXPR_CALL, EXPR_MEMBER, EXPR_INDEX, EXPR_LAMBDA,
    EXPR_MATCH, EXPR_NEW, EXPR_THIS, EXPR_GROUP
} ExprType;

struct Param {
    char *name;
    char *type_ann;
    Expr *default_value;
};

typedef struct {
    char *name; /* 命名实参，NULL 表示位置实参 */
    Expr *value;
    Value direct;
    int has_direct;
} Arg;

typedef struct { char *key; Pattern *pattern; } MapPatternEntry;

typedef struct {
    Pattern *pattern;
    Expr *guard;
    Expr *body;
    Stmt *block;
    int is_block;
} MatchCase;

typedef enum {
    PAT_WILDCARD, PAT_IDENT, PAT_LITERAL, PAT_ALT,
    PAT_LIST, PAT_MAP, PAT_CLASS
} PatternType;

struct Pattern {
    PatternType type;
    char *name;
    Value literal;
    Pattern **alternatives;
    int alt_count;
    Pattern **items;
    int item_count;
    MapPatternEntry *map_entries;
    int map_count;
    Pattern **fields;
    int field_count;
    int has_fields;
    int line;
};

struct Expr {
    ExprType type;
    int line;
    double number;
    int boolean;
    char *string; /* EXPR_STRING / EXPR_IDENT */
    TemplatePart *parts;
    Expr **part_exprs;
    int part_count;
    Expr **items;
    int item_count;
    char **map_keys;
    Expr **map_values;
    int map_count;
    char op;        /* EXPR_UNARY */
    char *binop;    /* EXPR_BINARY */
    Expr *left;
    Expr *right;
    Expr *target;
    char *assign_op;
    Expr *assign_value;
    Expr *callee;
    Arg **args;
    int arg_count;
    Expr *object;
    char *name;
    int optional;
    Expr *index;
    Param **params;
    int param_count;
    Expr *body_expr;
    Stmt *body_block;
    int is_block;
    MatchCase *cases;
    int case_count;
    char *class_name;
    char *ret_type;
};

typedef enum {
    STMT_VAR, STMT_FN, STMT_CLASS, STMT_EXPR, STMT_IF, STMT_WHILE, STMT_FOR,
    STMT_RETURN, STMT_BREAK, STMT_CONTINUE, STMT_THROW, STMT_TRY,
    STMT_IMPORT, STMT_BLOCK
} StmtType;

struct Stmt {
    StmtType type;
    int line;
    char *name;
    int is_const;
    char *type_ann;
    Expr *init;
    Param **params;
    int param_count;
    char *ret_type;
    Stmt *body;
    FieldDef **fields;
    int field_count;
    MethodDef **methods;
    int method_count;
    Expr *expr;
    Expr *test;
    Stmt *consequent;
    Stmt *alternate;
    Pattern *target;
    Expr *iterable;
    Expr *value;
    Stmt *block;
    Stmt **stmts;
    int stmt_count;
    char *param;
    Stmt *handler;
    Stmt *finalizer;
    char *source;
    char *alias;
};

typedef struct { Stmt **body; int count; } Program;

/* ---------------------- 解析 ---------------------- */
int mx_parse(const char *source, const char *filename, Program *out, MxError *err);
int mx_parse_expression_source(const char *source, const char *filename, int line,
                               Expr **out, MxError *err);

/* ---------------------- 作用域 ---------------------- */
typedef struct ScopeEntry {
    char *name;
    Value value;
    int is_const;
    struct ScopeEntry *next;
} ScopeEntry;

struct Env {
    ScopeEntry **buckets;
    int bucket_count;
    int count;
    Env *parent;
};

Env *env_new(Env *parent);
void env_define(Env *env, const char *name, Value value);
void env_define_const(Env *env, const char *name, Value value);
int env_get(Env *env, const char *name, Value *out);
int env_set(Env *env, const char *name, Value value);
int env_has_local(Env *env, const char *name);

/* ---------------------- 解释器 ---------------------- */
struct Interp {
    Env *globals;
    MxError err;
    ModuleEntry *modules;
    char *root_dir;
    char *current_file;
    FILE *out;
    FILE *in;
    int call_depth;
};

Interp *mx_interp_new(void);
void mx_interp_free(Interp *interp);
void mx_error_set(Interp *interp, MxStatus status, int line, const char *fmt, ...);
void mx_error_format(const MxError *err, const char *filename, char *buf, size_t size);
int mx_run_source(Interp *interp, const char *source, const char *filename, Value *out);
int mx_run_file(Interp *interp, const char *path, Value *out);
int mx_exec_block(Interp *interp, Stmt *block, Env *env, Value *out);
int mx_eval_expr(Interp *interp, Expr *expr, Env *env, Value *out);
int mx_call_value(Interp *interp, Value fn, int argc, Value *args, Value self, Value *out);
int mx_call_named(Interp *interp, Value fn, int argc, Arg **args, Env *env, Value self, Value *out);
int mx_check_type(const char *type_ann, Value v);

/* ---------------------- 内建 ---------------------- */
void mx_install_builtins(Interp *interp);
int mx_builtin_method(Interp *interp, Value target, const char *name, int argc,
                      Value *args, Value self, Value *out);

/* ---------------------- 模块 ---------------------- */
Value mx_load_module(Interp *interp, const char *source, const char *from_file);
void mx_modules_free(Interp *interp);

/* ---------------------- CLI / REPL ---------------------- */
int mx_cli_main(int argc, char **argv);
int mx_repl_run(Interp *interp);

#endif /* MATRIXLANG_H */
