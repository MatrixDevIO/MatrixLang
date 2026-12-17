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
typedef struct ClassObj ClassObj;   /* 类自引用（super 指针）需要 */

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

/* Obj 仅作类型标签，具体字段在各对象结构体中定义 */
typedef struct Obj {
    ObjType type;
} Obj;

typedef struct {
    ObjType type;
    int ref_count;        /* 引用计数（渐进式 GC） */
    size_t length;
    char *chars;
} StringObj;

typedef struct {
    ObjType type;
    int ref_count;
    int count;
    int capacity;
    Value *items;
} ListObj;

typedef struct { char *key; Value value; } MapEntry;

typedef struct {
    ObjType type;
    int ref_count;
    int count;
    int capacity;
    MapEntry *entries;
} MapObj;

typedef struct {
    ObjType type;
    int ref_count;
    int rows;
    int cols;
    double *data;
} MatrixObj;

/* 原生函数：self 为方法接收者（无接收者时为 NIL） */
typedef int (*NativeFn)(Interp *interp, int argc, Value *args, Value self, Value *out);

typedef struct {
    ObjType type;
    int ref_count;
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
    ClassObj *owner;     /* 方法所属类（super 解析用），自由函数为 NULL */
} FunctionObj;

typedef struct { char *name; Expr *init; char *type_ann; } FieldDef;

typedef struct {
    char *name;
    Param **params;
    int param_count;
    Stmt *body;
    char *ret_type;
} MethodDef;

struct ClassObj {
    ObjType type;
    int ref_count;
    char *name;
    FieldDef **fields;
    int field_count;
    FunctionObj **methods;
    int method_count;
    Env *env;
    ClassObj *super;   /* 父类（class A extends B），无继承时为 NULL */
};

typedef struct {
    ObjType type;
    int ref_count;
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
/* 分配器统计：mx_alloc 调用次数与底层 malloc 次数 */
void mx_alloc_stats(unsigned long long *calls, unsigned long long *mallocs);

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

/* ---- 引用计数（渐进式 GC 骨架）----
 * mx_retain(v)  ：对象引用计数 +1（仅对堆对象有效）
 * mx_release(v) ：引用计数 -1，归 0 时递归释放对象及其内部引用
 * 注意：当前解释器仍以 arena 回收为主路径，这两个原语已可用但未在所有
 *       绑定点配对；用于后续逐点接入，避免一次性大改破坏现有行为。 */
void mx_retain(Value v);
void mx_release(Value v);
/* 若 old 与 new 不是同一堆对象，则释放 old（绑定覆盖的安全释放） */
void mx_release_if_distinct(Value old, Value newer);

/* ---- 细粒度 GC：对象追踪、统计与显式回收 ---- */
typedef struct {
    long allocations;   /* 已分配的堆对象总数 */
    long live;          /* 当前存活（release 未归零）的对象数 */
    long collected;     /* 已被回收（归零并释放内部引用）的对象数 */
    long bytes_freed;   /* 递归释放的内部 Value 槽位数 */
    int  enabled;       /* 自动回收是否启用 */
} GcStats;

void mx_gc_track(Value v);      /* 注册一个堆对象到 GC 追踪表 */
GcStats mx_gc_stats(void);      /* 获取 GC 统计快照 */
int mx_gc_collect(void);        /* 回收所有 ref_count<=0 的对象，返回回收数 */
void mx_gc_set_enabled(int on); /* 开关自动回收（当前仅影响统计标志） */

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
    EXPR_MATCH, EXPR_NEW, EXPR_THIS, EXPR_SUPER, EXPR_GROUP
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
    char *super_name;   /* STMT_CLASS：父类名（extends B），无则 NULL */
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
    /* 命令行参数（供 args() 内建使用；argv[0] 为程序名） */
    char **argv;
    int argc;
};

/* 目录扫描回调：name 为条目名，is_dir 非 0 表示目录 */
typedef void (*MxDirEntryFn)(void *ctx, const char *name, int is_dir);

/* 平台相关目录/文件系统操作（Windows 实现见 syswin.c，POSIX 见 builtins.c） */
/* 获取当前进程的真实可执行文件路径（写入 out，成功返回 1，失败返回 0）。
 * 供 mx compile 推导核心源码目录使用，不依赖 argv[0] 是否带路径。 */
int mx_exe_path(char *out, size_t out_size);
void mx_scan_dir(const char *path, MxDirEntryFn fn, void *ctx);
/* 返回 1 表示创建成功或已存在，0 表示失败 */
int mx_make_dir(const char *path);
/* 返回非 0 表示路径是目录 */
int mx_is_dir(const char *path);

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

/* ---------------------- 性能剖析 ---------------------- */
void mx_profile_set_report(const char *text); /* 设置 profile_report() 返回的文本 */

/* ---------------------- CLI / REPL ---------------------- */
int mx_cli_main(int argc, char **argv);
int mx_repl_run(Interp *interp);

#endif /* MATRIXLANG_H */
