/* ============================================================
 * src/interp.c —— 树遍历求值器
 *
 * 负责：作用域与闭包、函数调用、类与实例、模式匹配、管道、
 *       异常（try/catch/finally）、赋值与成员访问。
 * ============================================================ */
#include "mx.h"

#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------- 作用域 ---------------------- */

static unsigned long hash_string(const char *s) {
    unsigned long h = 1469598103934665603UL;
    while (*s) {
        h ^= (unsigned char)*s++;
        h *= 1099511628211UL;
    }
    return h;
}

Env *env_new(Env *parent) {
    Env *env = (Env *)mx_calloc(1, sizeof(Env));
    env->bucket_count = 16;
    env->buckets = (ScopeEntry **)mx_calloc((size_t)env->bucket_count, sizeof(ScopeEntry *));
    env->count = 0;
    env->parent = parent;
    return env;
}

static ScopeEntry *env_find_local(Env *env, const char *name) {
    unsigned long h = hash_string(name) % (unsigned long)env->bucket_count;
    ScopeEntry *e = env->buckets[h];
    while (e) {
        if (strcmp(e->name, name) == 0) return e;
        e = e->next;
    }
    return NULL;
}

void env_define(Env *env, const char *name, Value value) {
    ScopeEntry *e = env_find_local(env, name);
    if (e) {
        /* 绑定被覆盖：旧值失去该引用（细粒度 GC） */
        mx_release_if_distinct(e->value, value);
        e->value = value;
        return;
    }
    unsigned long h = hash_string(name) % (unsigned long)env->bucket_count;
    e = (ScopeEntry *)mx_calloc(1, sizeof(ScopeEntry));
    e->name = mx_strdup(name);
    e->value = value;
    e->next = env->buckets[h];
    env->buckets[h] = e;
    env->count++;
}

void env_define_const(Env *env, const char *name, Value value) {
    env_define(env, name, value);
    ScopeEntry *e = env_find_local(env, name);
    if (e) e->is_const = 1;
}

int env_get(Env *env, const char *name, Value *out) {
    Env *scope = env;
    while (scope) {
        ScopeEntry *e = env_find_local(scope, name);
        if (e) {
            *out = e->value;
            return 1;
        }
        scope = scope->parent;
    }
    return 0;
}

int env_set(Env *env, const char *name, Value value) {
    Env *scope = env;
    while (scope) {
        ScopeEntry *e = env_find_local(scope, name);
        if (e) {
            if (e->is_const) return -1;
            /* 赋值覆盖：旧值失去该引用（细粒度 GC） */
            mx_release_if_distinct(e->value, value);
            e->value = value;
            return 1;
        }
        scope = scope->parent;
    }
    return 0;
}

int env_has_local(Env *env, const char *name) {
    return env_find_local(env, name) != NULL;
}

/* ---------------------- 错误 ---------------------- */

void mx_error_set(Interp *in, MxStatus status, int line, const char *fmt, ...) {
    va_list args;
    in->err.status = status;
    in->err.line = line;
    in->err.value = mx_nil();
    va_start(args, fmt);
    vsnprintf(in->err.message, sizeof(in->err.message), fmt, args);
    va_end(args);
}

void mx_error_format(const MxError *err, const char *filename, char *buf, size_t size) {
    const char *kind = "Error";
    if (err->status == MX_ERR_THROW) {
        StrBuf sb;
        sb_init(&sb);
        mx_repr(err->value, &sb);
        if (err->line > 0 && filename) {
            snprintf(buf, size, "%s:%d: uncaught exception: %s", filename, err->line, sb.data);
        } else {
            snprintf(buf, size, "uncaught exception: %s", sb.data);
        }
        return;
    }
    switch (err->status) {
        case MX_ERR_LEX: kind = "SyntaxError"; break;
        case MX_ERR_PARSE: kind = "SyntaxError"; break;
        case MX_ERR_RUNTIME: kind = "RuntimeError"; break;
        case MX_ERR_THROW: kind = "Error"; break;
        default: kind = "Error"; break;
    }
    if (err->line > 0 && filename) {
        snprintf(buf, size, "%s:%d: %s: %s", filename, err->line, kind, err->message);
    } else if (err->line > 0) {
        snprintf(buf, size, "line %d: %s: %s", err->line, kind, err->message);
    } else {
        snprintf(buf, size, "%s: %s", kind, err->message);
    }
}

int mx_check_type(const char *ann, Value v) {
    if (!ann) return 1;
    if (strcmp(ann, "any") == 0) return 1;
    if (strcmp(ann, "number") == 0) return v.type == VAL_NUMBER;
    if (strcmp(ann, "string") == 0) return v.type == VAL_STRING;
    if (strcmp(ann, "bool") == 0 || strcmp(ann, "boolean") == 0) return v.type == VAL_BOOL;
    if (strcmp(ann, "list") == 0) return v.type == VAL_LIST;
    if (strcmp(ann, "map") == 0) return v.type == VAL_MAP;
    if (strcmp(ann, "matrix") == 0) return v.type == VAL_MATRIX;
    if (strcmp(ann, "function") == 0 || strcmp(ann, "fn") == 0) return v.type == VAL_FUNCTION;
    if (strcmp(ann, "null") == 0) return v.type == VAL_NIL;
    if (strcmp(ann, "instance") == 0) return v.type == VAL_INSTANCE;
    return 1;
}

/* ---------------------- 前向声明 ---------------------- */

static int eval_expr(Interp *in, Expr *e, Env *env, Value *out);
static int exec_stmt(Interp *in, Stmt *s, Env *env, Value *out);
static int exec_block(Interp *in, Stmt *block, Env *env, Value *out);
static int match_pattern(Interp *in, Pattern *pat, Value value, Env *env, int *matched);
static int call_with_args(Interp *in, Value fn, Arg **args, int argc, Env *env, Value self, Value *out);
static int instance_field_index(ClassObj *cls, const char *name);
static int class_name_in_chain(ClassObj *cls, const char *name);

/* ---------------------- 二元运算 ---------------------- */

static int string_concat(const char *a, const char *b, Value *out) {
    size_t la = strlen(a);
    size_t lb = strlen(b);
    char *buf = (char *)mx_alloc(la + lb + 1);
    memcpy(buf, a, la);
    memcpy(buf + la, b, lb + 1);
    *out = mx_string_n(buf, la + lb);
    return MX_OK;
}

static int matrix_dims(Value m, int *rows, int *cols) {
    MatrixObj *obj = (MatrixObj *)m.as.obj;
    *rows = obj->rows;
    *cols = obj->cols;
    return MX_OK;
}

static int binary_op(Interp *in, const char *op, Value a, Value b, int line, Value *out) {
    if (strcmp(op, "+") == 0) {
        if (a.type == VAL_NUMBER && b.type == VAL_NUMBER) {
            *out = mx_number(a.as.number + b.as.number);
            return MX_OK;
        }
        if (a.type == VAL_STRING && b.type == VAL_STRING) {
            StringObj *x = (StringObj *)a.as.obj;
            StringObj *y = (StringObj *)b.as.obj;
            char *buf = (char *)mx_alloc(x->length + y->length + 1);
            memcpy(buf, x->chars, x->length);
            memcpy(buf + x->length, y->chars, y->length + 1);
            *out = mx_string_n(buf, x->length + y->length);
            return MX_OK;
        }
        if (a.type == VAL_LIST && b.type == VAL_LIST) {
            ListObj *x = (ListObj *)a.as.obj;
            ListObj *y = (ListObj *)b.as.obj;
            Value result = mx_new_list();
            for (int i = 0; i < x->count; i++) mx_list_push(result, x->items[i]);
            for (int i = 0; i < y->count; i++) mx_list_push(result, y->items[i]);
            *out = result;
            return MX_OK;
        }
        if (a.type == VAL_MAP && b.type == VAL_MAP) {
            MapObj *x = (MapObj *)a.as.obj;
            MapObj *y = (MapObj *)b.as.obj;
            Value result = mx_new_map();
            for (int i = 0; i < x->count; i++) mx_map_set(result, x->entries[i].key, x->entries[i].value);
            for (int i = 0; i < y->count; i++) mx_map_set(result, y->entries[i].key, y->entries[i].value);
            *out = result;
            return MX_OK;
        }
        if (a.type == VAL_MATRIX && b.type == VAL_MATRIX) {
            int ar, ac, br, bc;
            matrix_dims(a, &ar, &ac);
            matrix_dims(b, &br, &bc);
            if (ar != br || ac != bc) {
                mx_error_set(in, MX_ERR_RUNTIME, line,
                             "Matrix shapes do not match: %dx%d vs %dx%d", ar, ac, br, bc);
                return MX_ERR_RUNTIME;
            }
            *out = mx_matrix_add(a, b);
            return MX_OK;
        }
        if (a.type == VAL_MATRIX && b.type == VAL_NUMBER) {
            int rows, cols;
            matrix_dims(a, &rows, &cols);
            Value result = mx_new_matrix(rows, cols);
            for (int i = 0; i < rows * cols; i++) {
                mx_matrix_set(result, i / cols, i % cols,
                              mx_matrix_get(a, i / cols, i % cols) + b.as.number);
            }
            *out = result;
            return MX_OK;
        }
        mx_error_set(in, MX_ERR_RUNTIME, line, "Cannot add %s and %s",
                     mx_type_name(a), mx_type_name(b));
        return MX_ERR_RUNTIME;
    }

    if (strcmp(op, "-") == 0) {
        if (a.type == VAL_NUMBER && b.type == VAL_NUMBER) {
            *out = mx_number(a.as.number - b.as.number);
            return MX_OK;
        }
        if (a.type == VAL_MATRIX && b.type == VAL_MATRIX) {
            int ar, ac, br, bc;
            matrix_dims(a, &ar, &ac);
            matrix_dims(b, &br, &bc);
            if (ar != br || ac != bc) {
                mx_error_set(in, MX_ERR_RUNTIME, line,
                             "Matrix shapes do not match: %dx%d vs %dx%d", ar, ac, br, bc);
                return MX_ERR_RUNTIME;
            }
            Value result = mx_new_matrix(ar, ac);
            for (int i = 0; i < ar * ac; i++) {
                mx_matrix_set(result, i / ac, i % ac,
                              mx_matrix_get(a, i / ac, i % ac) - mx_matrix_get(b, i / ac, i % ac));
            }
            *out = result;
            return MX_OK;
        }
        if (a.type == VAL_MATRIX && b.type == VAL_NUMBER) {
            int rows, cols;
            matrix_dims(a, &rows, &cols);
            Value result = mx_new_matrix(rows, cols);
            for (int i = 0; i < rows * cols; i++) {
                mx_matrix_set(result, i / cols, i % cols,
                              mx_matrix_get(a, i / cols, i % cols) - b.as.number);
            }
            *out = result;
            return MX_OK;
        }
        mx_error_set(in, MX_ERR_RUNTIME, line, "Cannot subtract %s and %s",
                     mx_type_name(a), mx_type_name(b));
        return MX_ERR_RUNTIME;
    }

    if (strcmp(op, "*") == 0) {
        if (a.type == VAL_NUMBER && b.type == VAL_NUMBER) {
            *out = mx_number(a.as.number * b.as.number);
            return MX_OK;
        }
        if (a.type == VAL_MATRIX && b.type == VAL_MATRIX) {
            int ar, ac, br, bc;
            matrix_dims(a, &ar, &ac);
            matrix_dims(b, &br, &bc);
            if (ac != br) {
                mx_error_set(in, MX_ERR_RUNTIME, line,
                             "Matrix shapes do not match for multiplication: %dx%d * %dx%d",
                             ar, ac, br, bc);
                return MX_ERR_RUNTIME;
            }
            *out = mx_matrix_mul(a, b);
            return MX_OK;
        }
        if (a.type == VAL_MATRIX && b.type == VAL_NUMBER) {
            int rows, cols;
            matrix_dims(a, &rows, &cols);
            Value result = mx_new_matrix(rows, cols);
            for (int i = 0; i < rows * cols; i++) {
                mx_matrix_set(result, i / cols, i % cols,
                              mx_matrix_get(a, i / cols, i % cols) * b.as.number);
            }
            *out = result;
            return MX_OK;
        }
        if (a.type == VAL_NUMBER && b.type == VAL_MATRIX) {
            return binary_op(in, "*", b, a, line, out);
        }
        mx_error_set(in, MX_ERR_RUNTIME, line, "Cannot multiply %s and %s",
                     mx_type_name(a), mx_type_name(b));
        return MX_ERR_RUNTIME;
    }

    if (strcmp(op, "/") == 0) {
        if (a.type == VAL_NUMBER && b.type == VAL_NUMBER) {
            if (b.as.number == 0.0) {
                mx_error_set(in, MX_ERR_RUNTIME, line, "Division by zero");
                return MX_ERR_RUNTIME;
            }
            *out = mx_number(a.as.number / b.as.number);
            return MX_OK;
        }
        if (a.type == VAL_MATRIX && b.type == VAL_NUMBER) {
            if (b.as.number == 0.0) {
                mx_error_set(in, MX_ERR_RUNTIME, line, "Division by zero");
                return MX_ERR_RUNTIME;
            }
            int rows, cols;
            matrix_dims(a, &rows, &cols);
            Value result = mx_new_matrix(rows, cols);
            for (int i = 0; i < rows * cols; i++) {
                mx_matrix_set(result, i / cols, i % cols,
                              mx_matrix_get(a, i / cols, i % cols) / b.as.number);
            }
            *out = result;
            return MX_OK;
        }
        mx_error_set(in, MX_ERR_RUNTIME, line, "Cannot divide %s by %s",
                     mx_type_name(a), mx_type_name(b));
        return MX_ERR_RUNTIME;
    }

    if (strcmp(op, "%") == 0) {
        if (a.type == VAL_NUMBER && b.type == VAL_NUMBER) {
            if (b.as.number == 0.0) {
                mx_error_set(in, MX_ERR_RUNTIME, line, "Division by zero");
                return MX_ERR_RUNTIME;
            }
            *out = mx_number(fmod(a.as.number, b.as.number));
            return MX_OK;
        }
        mx_error_set(in, MX_ERR_RUNTIME, line, "Cannot take %s modulo %s",
                     mx_type_name(a), mx_type_name(b));
        return MX_ERR_RUNTIME;
    }

    if (strcmp(op, "==") == 0) {
        *out = mx_bool(mx_equals(a, b));
        return MX_OK;
    }
    if (strcmp(op, "!=") == 0) {
        *out = mx_bool(!mx_equals(a, b));
        return MX_OK;
    }
    if (strcmp(op, "<") == 0 || strcmp(op, "<=") == 0 ||
        strcmp(op, ">") == 0 || strcmp(op, ">=") == 0) {
        int cmp = 0;
        if (a.type == VAL_NUMBER && b.type == VAL_NUMBER) {
            cmp = a.as.number < b.as.number ? -1 : (a.as.number > b.as.number ? 1 : 0);
        } else if (a.type == VAL_STRING && b.type == VAL_STRING) {
            StringObj *x = (StringObj *)a.as.obj;
            StringObj *y = (StringObj *)b.as.obj;
            size_t n = x->length < y->length ? x->length : y->length;
            cmp = memcmp(x->chars, y->chars, n);
            if (cmp == 0) cmp = x->length < y->length ? -1 : (x->length > y->length ? 1 : 0);
            cmp = cmp < 0 ? -1 : (cmp > 0 ? 1 : 0);
        } else {
            mx_error_set(in, MX_ERR_RUNTIME, line, "Cannot compare %s and %s",
                         mx_type_name(a), mx_type_name(b));
            return MX_ERR_RUNTIME;
        }
        int result = 0;
        if (strcmp(op, "<") == 0) result = cmp < 0;
        else if (strcmp(op, "<=") == 0) result = cmp <= 0;
        else if (strcmp(op, ">") == 0) result = cmp > 0;
        else result = cmp >= 0;
        *out = mx_bool(result);
        return MX_OK;
    }

    mx_error_set(in, MX_ERR_RUNTIME, line, "Unknown operator %s", op);
    return MX_ERR_RUNTIME;
}

/* ---------------------- 模式匹配 ---------------------- */

static int match_pattern(Interp *in, Pattern *pat, Value value, Env *env, int *matched) {
    *matched = 0;
    if (!pat) return MX_OK;

    switch (pat->type) {
        case PAT_WILDCARD:
            *matched = 1;
            return MX_OK;
        case PAT_IDENT:
            env_define(env, pat->name, value);
            *matched = 1;
            return MX_OK;
        case PAT_LITERAL:
            *matched = mx_equals(pat->literal, value);
            return MX_OK;
        case PAT_ALT: {
            for (int i = 0; i < pat->alt_count; i++) {
                int m = 0;
                int st = match_pattern(in, pat->alternatives[i], value, env, &m);
                if (st != MX_OK) return st;
                if (m) {
                    *matched = 1;
                    return MX_OK;
                }
            }
            return MX_OK;
        }
        case PAT_LIST: {
            if (value.type != VAL_LIST) return MX_OK;
            ListObj *l = (ListObj *)value.as.obj;
            if (l->count != pat->item_count) return MX_OK;
            for (int i = 0; i < pat->item_count; i++) {
                int m = 0;
                int st = match_pattern(in, pat->items[i], l->items[i], env, &m);
                if (st != MX_OK) return st;
                if (!m) return MX_OK;
            }
            *matched = 1;
            return MX_OK;
        }
        case PAT_MAP: {
            if (value.type != VAL_MAP) return MX_OK;
            for (int i = 0; i < pat->map_count; i++) {
                MapPatternEntry *entry = &pat->map_entries[i];
                if (!mx_map_has(value, entry->key)) return MX_OK;
                int m = 0;
                int st = match_pattern(in, entry->pattern, mx_map_get(value, entry->key), env, &m);
                if (st != MX_OK) return st;
                if (!m) return MX_OK;
            }
            *matched = 1;
            return MX_OK;
        }
        case PAT_CLASS: {
            if (value.type != VAL_INSTANCE) return MX_OK;
            InstanceObj *inst = (InstanceObj *)value.as.obj;
            /* 多态：子类实例可匹配父类模式 */
            if (!class_name_in_chain(inst->klass, pat->name)) return MX_OK;
            if (pat->has_fields) {
                for (int i = 0; i < pat->field_count; i++) {
                    Pattern *field_pat = pat->fields[i];
                    if (field_pat->type != PAT_IDENT) continue;
                    /* 沿继承链按字段名定位（支持父类字段） */
                    int idx = instance_field_index(inst->klass, field_pat->name);
                    if (idx < 0) return MX_OK;
                    int m = 0;
                    int st = match_pattern(in, field_pat, inst->fields[idx], env, &m);
                    if (st != MX_OK) return st;
                    if (!m) return MX_OK;
                }
            }
            *matched = 1;
            return MX_OK;
        }
    }
    return MX_OK;
}

/* ---------------------- 成员与下标 ---------------------- */

/* 沿父链累计字段总数（父类字段排在前面，子类排在后面） */
static int class_total_field_count(ClassObj *cls) {
    int total = 0;
    for (ClassObj *c = cls; c != NULL; c = c->super) total += c->field_count;
    return total;
}

static int instance_field_index(ClassObj *cls, const char *name) {
    /* 先查父类链，累计偏移；父类字段排在子类字段前面 */
    int offset = 0;
    /* 收集从最远祖先到当前类的顺序（父先子后） */
    /* 简化：从当前类沿 super 向上递归，offset 反向累加。
     * 这里采用「先算祖先偏移」：递归版更直观。 */
    for (ClassObj *c = cls; c != NULL; c = c->super) {
        /* c 这一层字段在全局数组中的起始 = 它所有祖先字段总数 */
        int ancestor_offset = 0;
        for (ClassObj *a = cls; a != c; a = a->super) {
            /* 从 cls 到 c 之间经过的层都比 c 更靠近子类，
             * 实际全局顺序应为 祖先...->父->子，因此 c 的偏移 = (其祖先总数) */
            (void)a;
        }
        /* 计算 c 的祖先总数（不含 c 自身，从 c->super 向上） */
        int base = 0;
        for (ClassObj *p = c->super; p != NULL; p = p->super) base += p->field_count;
        for (int i = 0; i < c->field_count; i++) {
            if (strcmp(c->fields[i]->name, name) == 0) return base + i;
        }
        (void)offset;
    }
    return -1;
}

static FunctionObj *class_find_method(ClassObj *cls, const char *name) {
    for (ClassObj *c = cls; c != NULL; c = c->super) {
        for (int i = 0; i < c->method_count; i++) {
            if (c->methods[i] && strcmp(c->methods[i]->name, name) == 0) return c->methods[i];
        }
    }
    return NULL;
}

/* 判断实例的类（或其祖先）是否名为 name，用于多态类模式匹配 */
static int class_name_in_chain(ClassObj *cls, const char *name) {
    for (ClassObj *c = cls; c != NULL; c = c->super) {
        if (strcmp(c->name, name) == 0) return 1;
    }
    return 0;
}

/* "super" 内部隐藏绑定的键名（含 \1，源码无法直接输入） */
#define MX_HIDDEN_SUPER "\1super"

/* 解析当前方法上下文的 super：返回 this 实例与"起始查找父类"。
 * super 相对于定义方法的类（fn->owner）而非实例的运行时类，
 * 因此子类继承来的方法里 super 仍指向定义类的父类（正确的虚分派语义）。 */
static int eval_super(Interp *in, Env *env, int line, Value *selfOut, ClassObj **superOut) {
    Value self;
    if (!env_get(env, "this", &self) || self.type != VAL_INSTANCE) {
        mx_error_set(in, MX_ERR_RUNTIME, line,
                     "\"super\" is only available inside methods");
        return MX_ERR_RUNTIME;
    }
    ClassObj *owner = NULL;
    Value sv;
    if (env_get(env, MX_HIDDEN_SUPER, &sv) && sv.type == VAL_CLASS) {
        owner = (ClassObj *)sv.as.obj;
    }
    if (!owner) owner = ((InstanceObj *)self.as.obj)->klass;
    *selfOut = self;
    *superOut = owner->super;
    if (!*superOut) {
        mx_error_set(in, MX_ERR_RUNTIME, line,
                     "Class %s has no super class", owner->name);
        return MX_ERR_RUNTIME;
    }
    return MX_OK;
}

static int eval_member(Interp *in, Expr *e, Env *env, Value *out) {
    /* super.field：从父类链查找字段 */
    if (e->object->type == EXPR_SUPER) {
        Value self;
        ClassObj *super = NULL;
        int st = eval_super(in, env, e->line, &self, &super);
        if (st != MX_OK) return st;
        InstanceObj *inst = (InstanceObj *)self.as.obj;
        int idx = instance_field_index(super, e->name);
        if (idx >= 0) {
            *out = inst->fields[idx];
            return MX_OK;
        }
        mx_error_set(in, MX_ERR_RUNTIME, e->line,
                     "Super class %s has no field \"%s\"", super->name, e->name);
        return MX_ERR_RUNTIME;
    }
    Value obj;
    int st = eval_expr(in, e->object, env, &obj);
    if (st != MX_OK) return st;

    if (e->optional && (obj.type == VAL_NIL)) {
        *out = mx_nil();
        return MX_OK;
    }

    switch (obj.type) {
        case VAL_INSTANCE: {
            InstanceObj *inst = (InstanceObj *)obj.as.obj;
            int idx = instance_field_index(inst->klass, e->name);
            if (idx >= 0) {
                *out = inst->fields[idx];
                return MX_OK;
            }
            if (class_find_method(inst->klass, e->name)) {
                mx_error_set(in, MX_ERR_RUNTIME, e->line,
                             "Method \"%s\" must be called with parentheses", e->name);
                return MX_ERR_RUNTIME;
            }
            mx_error_set(in, MX_ERR_RUNTIME, e->line,
                         "Instance of %s has no field \"%s\"", inst->klass->name, e->name);
            return MX_ERR_RUNTIME;
        }
        case VAL_MAP:
            *out = mx_map_get(obj, e->name);
            return MX_OK;
        case VAL_LIST:
            mx_error_set(in, MX_ERR_RUNTIME, e->line, "Lists do not have members, use indexing");
            return MX_ERR_RUNTIME;
        case VAL_STRING:
            mx_error_set(in, MX_ERR_RUNTIME, e->line, "Strings do not have members");
            return MX_ERR_RUNTIME;
        case VAL_MATRIX:
            mx_error_set(in, MX_ERR_RUNTIME, e->line,
                         "Matrices do not have members, use indexing or matrix methods");
            return MX_ERR_RUNTIME;
        default:
            mx_error_set(in, MX_ERR_RUNTIME, e->line, "%s has no member \"%s\"",
                         mx_type_name(obj), e->name);
            return MX_ERR_RUNTIME;
    }
}

static int eval_index(Interp *in, Expr *e, Env *env, Value *out) {
    Value obj;
    int st = eval_expr(in, e->object, env, &obj);
    if (st != MX_OK) return st;
    Value index;
    st = eval_expr(in, e->index, env, &index);
    if (st != MX_OK) return st;

    switch (obj.type) {
        case VAL_LIST: {
            if (index.type != VAL_NUMBER) {
                mx_error_set(in, MX_ERR_RUNTIME, e->line, "List index must be a number");
                return MX_ERR_RUNTIME;
            }
            int idx = (int)index.as.number;
            Value item;
            if (!mx_list_get(obj, idx, &item)) {
                mx_error_set(in, MX_ERR_RUNTIME, e->line, "List index out of range: %d", idx);
                return MX_ERR_RUNTIME;
            }
            *out = item;
            return MX_OK;
        }
        case VAL_MAP: {
            char *key = NULL;
            if (index.type == VAL_STRING) {
                key = ((StringObj *)index.as.obj)->chars;
            } else if (index.type == VAL_NUMBER) {
                StrBuf sb;
                sb_init(&sb);
                mx_to_string(index, &sb);
                key = sb.data;
            } else {
                mx_error_set(in, MX_ERR_RUNTIME, e->line, "Map key must be a string");
                return MX_ERR_RUNTIME;
            }
            *out = mx_map_get(obj, key);
            return MX_OK;
        }
        case VAL_STRING: {
            if (index.type != VAL_NUMBER) {
                mx_error_set(in, MX_ERR_RUNTIME, e->line, "String index must be a number");
                return MX_ERR_RUNTIME;
            }
            StringObj *s = (StringObj *)obj.as.obj;
            int idx = (int)index.as.number;
            if (idx < 0) idx += (int)s->length;
            if (idx < 0 || idx >= (int)s->length) {
                mx_error_set(in, MX_ERR_RUNTIME, e->line, "String index out of range: %d", idx);
                return MX_ERR_RUNTIME;
            }
            *out = mx_string_n(s->chars + idx, 1);
            return MX_OK;
        }
        case VAL_MATRIX: {
            if (index.type != VAL_NUMBER) {
                mx_error_set(in, MX_ERR_RUNTIME, e->line, "Matrix index must be a number");
                return MX_ERR_RUNTIME;
            }
            MatrixObj *m = (MatrixObj *)obj.as.obj;
            int idx = (int)index.as.number;
            if (idx < 0) idx += m->rows;
            if (idx < 0 || idx >= m->rows) {
                mx_error_set(in, MX_ERR_RUNTIME, e->line, "Matrix row out of range: %d", idx);
                return MX_ERR_RUNTIME;
            }
            Value row = mx_new_list();
            for (int c = 0; c < m->cols; c++) {
                mx_list_push(row, mx_number(m->data[idx * m->cols + c]));
            }
            *out = row;
            return MX_OK;
        }
        default:
            mx_error_set(in, MX_ERR_RUNTIME, e->line, "%s cannot be indexed", mx_type_name(obj));
            return MX_ERR_RUNTIME;
    }
}

/* ---------------------- 调用 ---------------------- */

static int arg_value(Interp *in, Arg *arg, Env *env, Value *out) {
    if (arg->has_direct) {
        *out = arg->direct;
        return MX_OK;
    }
    return eval_expr(in, arg->value, env, out);
}

static int eval_args(Interp *in, Arg **args, int argc, Env *env, Value **out_values, int *out_count) {
    Value *values = (Value *)mx_calloc((size_t)(argc > 0 ? argc : 1), sizeof(Value));
    for (int i = 0; i < argc; i++) {
        int st = arg_value(in, args[i], env, &values[i]);
        if (st != MX_OK) return st;
    }
    *out_values = values;
    *out_count = argc;
    return MX_OK;
}

static int instantiate_class(Interp *in, ClassObj *cls, Arg **args, int argc, Env *env, Value *out) {
    int total = class_total_field_count(cls);
    InstanceObj *inst = (InstanceObj *)mx_calloc(1, sizeof(InstanceObj));
    inst->type = OBJ_INSTANCE;
    inst->klass = cls;
    inst->count = total;
    inst->fields = (Value *)mx_calloc((size_t)(total > 0 ? total : 1), sizeof(Value));
    /* 沿父链初始化字段，父类在前、子类在后，与 instance_field_index 的布局一致 */
    for (ClassObj *c = cls; c != NULL; c = c->super) {
        int base = 0;
        for (ClassObj *p = c->super; p != NULL; p = p->super) base += p->field_count;
        for (int i = 0; i < c->field_count; i++) {
            int slot = base + i;
            inst->fields[slot] = mx_nil();
            FieldDef *fd = c->fields[i];
            if (fd->init) {
                int st = eval_expr(in, fd->init, c->env, &inst->fields[slot]);
                if (st != MX_OK) return st;
            }
            if (fd->type_ann && !mx_check_type(fd->type_ann, inst->fields[slot])) {
                mx_error_set(in, MX_ERR_RUNTIME, 0,
                             "Field %s.%s expects %s but got %s", c->name, fd->name,
                             fd->type_ann, mx_type_name(inst->fields[slot]));
                return MX_ERR_RUNTIME;
            }
        }
    }

    inst->ref_count = 1;
    Value instance_value;
    instance_value.type = VAL_INSTANCE;
    instance_value.as.obj = (Obj *)inst;
    mx_gc_track(instance_value);

    FunctionObj *init = class_find_method(cls, "init");
    if (init) {
        Value result;
        int st = call_with_args(in, (Value){ VAL_FUNCTION, { .obj = (Obj *)init } }, args, argc,
                                env, instance_value, &result);
        if (st != MX_OK) return st;
    } else if (argc > 0) {
        mx_error_set(in, MX_ERR_RUNTIME, 0, "Class %s has no init method", cls->name);
        return MX_ERR_RUNTIME;
    }
    *out = instance_value;
    return MX_OK;
}

static int call_user_function(Interp *in, FunctionObj *fn, Arg **args, int argc, Env *env,
                              Value self, Value *out) {
    Env *scope = env_new(fn->closure);
    if (self.type != VAL_NIL) env_define(scope, "this", self);
    /* 方法的 super 相对于定义它的类：把 owner 藏在作用域里供 super 解析 */
    if (fn->owner) {
        Value owner_val;
        owner_val.type = VAL_CLASS;
        owner_val.as.obj = (Obj *)fn->owner;
        env_define(scope, MX_HIDDEN_SUPER, owner_val);
    }

    int positional = 0;
    for (int i = 0; i < argc; i++) {
        if (args[i]->name == NULL) positional++;
    }

    /* 第一遍：按名字匹配实参（命名实参） */
    int slots = fn->param_count > 0 ? fn->param_count : 1;
    Value *values = (Value *)mx_calloc((size_t)slots, sizeof(Value));
    int *filled = (int *)mx_calloc((size_t)slots, sizeof(int));
    for (int i = 0; i < fn->param_count; i++) {
        for (int j = 0; j < argc; j++) {
            if (args[j]->name && strcmp(args[j]->name, fn->params[i]->name) == 0) {
                int st = arg_value(in, args[j], env, &values[i]);
                if (st != MX_OK) return st;
                filled[i] = 1;
                break;
            }
        }
    }

    /* 第二遍：未命名的形参按顺序取位置实参 */
    int pos = 0;
    for (int i = 0; i < fn->param_count; i++) {
        if (filled[i]) continue;
        while (pos < argc && args[pos]->name != NULL) pos++;
        if (pos >= argc) break;
        int st = arg_value(in, args[pos], env, &values[i]);
        if (st != MX_OK) return st;
        filled[i] = 1;
        pos++;
    }

    /* 第三遍：默认值与类型检查 */
    for (int i = 0; i < fn->param_count; i++) {
        Param *param = fn->params[i];
        if (!filled[i] && param->default_value) {
            int st = eval_expr(in, param->default_value, scope, &values[i]);
            if (st != MX_OK) return st;
            filled[i] = 1;
        }
        if (!filled[i]) {
            mx_error_set(in, MX_ERR_RUNTIME, 0, "Missing argument \"%s\" for %s",
                         param->name, fn->name ? fn->name : "function");
            return MX_ERR_RUNTIME;
        }
        if (param->type_ann && !mx_check_type(param->type_ann, values[i])) {
            mx_error_set(in, MX_ERR_RUNTIME, 0, "Argument \"%s\" expects %s but got %s",
                         param->name, param->type_ann, mx_type_name(values[i]));
            return MX_ERR_RUNTIME;
        }
        env_define(scope, param->name, values[i]);
    }

    if (positional > fn->param_count) {
        mx_error_set(in, MX_ERR_RUNTIME, 0, "Too many arguments for %s",
                     fn->name ? fn->name : "function");
        return MX_ERR_RUNTIME;
    }

    in->call_depth++;
    if (in->call_depth > 2000) {
        in->call_depth--;
        mx_error_set(in, MX_ERR_RUNTIME, 0, "Maximum call depth exceeded");
        return MX_ERR_RUNTIME;
    }

    Value result = mx_nil();
    int st;
    if (fn->is_block) {
        st = exec_block(in, fn->body, scope, &result);
        if (st == MX_FLOW_RETURN) {
            st = MX_OK;
        }
    } else {
        st = eval_expr(in, fn->expr_body, scope, &result);
    }
    in->call_depth--;

    if (st != MX_OK) return st;

    if (fn->ret_type && !mx_check_type(fn->ret_type, result)) {
        mx_error_set(in, MX_ERR_RUNTIME, 0, "Function %s expects to return %s but got %s",
                     fn->name ? fn->name : "anonymous", fn->ret_type, mx_type_name(result));
        return MX_ERR_RUNTIME;
    }
    *out = result;
    return MX_OK;
}

static int call_with_args(Interp *in, Value fn, Arg **args, int argc, Env *env, Value self, Value *out) {
    if (fn.type == VAL_CLASS) {
        ClassObj *cls = (ClassObj *)fn.as.obj;
        return instantiate_class(in, cls, args, argc, env, out);
    }
    if (fn.type != VAL_FUNCTION) {
        mx_error_set(in, MX_ERR_RUNTIME, 0, "%s is not callable", mx_type_name(fn));
        return MX_ERR_RUNTIME;
    }
    FunctionObj *f = (FunctionObj *)fn.as.obj;
    if (f->is_native) {
        Value *values = NULL;
        int count = 0;
        int st = eval_args(in, args, argc, env, &values, &count);
        if (st != MX_OK) return st;
        return f->native(in, count, values, self, out);
    }
    return call_user_function(in, f, args, argc, env, self, out);
}

int mx_call_value(Interp *in, Value fn, int argc, Value *values, Value self, Value *out) {
    Arg **args = (Arg **)mx_calloc((size_t)(argc > 0 ? argc : 1), sizeof(Arg *));
    for (int i = 0; i < argc; i++) {
        args[i] = (Arg *)mx_calloc(1, sizeof(Arg));
        args[i]->has_direct = 1;
        args[i]->direct = values[i];
    }
    return call_with_args(in, fn, args, argc, in->globals, self, out);
}

int mx_call_named(Interp *in, Value fn, int argc, Arg **args, Env *env, Value self, Value *out) {
    return call_with_args(in, fn, args, argc, env, self, out);
}

/* 可调用目标：普通函数 / 实例方法 / 内建方法 */
typedef struct {
    int kind; /* 0=function, 1=instance method, 2=builtin method */
    Value fn;
    Value self;
    Value target;
    char *name;
} Callee;

static int resolve_callee(Interp *in, Expr *node, Env *env, Callee *out) {
    if (node->type == EXPR_IDENT) {
        Value value;
        if (!env_get(env, node->string, &value)) {
            mx_error_set(in, MX_ERR_RUNTIME, node->line, "Undefined function: %s", node->string);
            return MX_ERR_RUNTIME;
        }
        if (value.type != VAL_FUNCTION && value.type != VAL_CLASS) {
            mx_error_set(in, MX_ERR_RUNTIME, node->line, "%s is not callable", node->string);
            return MX_ERR_RUNTIME;
        }
        out->kind = 0;
        out->fn = value;
        out->self = mx_nil();
        return MX_OK;
    }
    if (node->type == EXPR_MEMBER) {
        /* super.method(...) —— 从父类开始查找，self 保持为当前实例 */
        if (node->object->type == EXPR_SUPER) {
            Value self;
            ClassObj *super = NULL;
            int st = eval_super(in, env, node->line, &self, &super);
            if (st != MX_OK) return st;
            FunctionObj *method = class_find_method(super, node->name);
            if (!method) {
                mx_error_set(in, MX_ERR_RUNTIME, node->line,
                             "Super class %s has no method \"%s\"", super->name, node->name);
                return MX_ERR_RUNTIME;
            }
            out->kind = 1;
            out->fn.type = VAL_FUNCTION;
            out->fn.as.obj = (Obj *)method;
            out->self = self;
            return MX_OK;
        }
        Value obj;
        int st = eval_expr(in, node->object, env, &obj);
        if (st != MX_OK) return st;
        if (obj.type == VAL_INSTANCE) {
            InstanceObj *inst = (InstanceObj *)obj.as.obj;
            FunctionObj *method = class_find_method(inst->klass, node->name);
            if (!method) {
                mx_error_set(in, MX_ERR_RUNTIME, node->line,
                             "Instance of %s has no method \"%s\"", inst->klass->name, node->name);
                return MX_ERR_RUNTIME;
            }
            out->kind = 1;
            out->fn.type = VAL_FUNCTION;
            out->fn.as.obj = (Obj *)method;
            out->self = obj;
            return MX_OK;
        }
        if (obj.type == VAL_MAP) {
            Value member = mx_map_get(obj, node->name);
            if (member.type == VAL_FUNCTION || member.type == VAL_CLASS) {
                out->kind = 0;
                out->fn = member;
                out->self = mx_nil();
                return MX_OK;
            }
        }
        if (obj.type == VAL_LIST || obj.type == VAL_MAP || obj.type == VAL_STRING ||
            obj.type == VAL_MATRIX) {
            out->kind = 2;
            out->target = obj;
            out->name = node->name;
            out->self = mx_nil();
            return MX_OK;
        }
        mx_error_set(in, MX_ERR_RUNTIME, node->line, "%s has no method \"%s\"",
                     mx_type_name(obj), node->name);
        return MX_ERR_RUNTIME;
    }
    Value value;
    int st = eval_expr(in, node, env, &value);
    if (st != MX_OK) return st;
    if (value.type != VAL_FUNCTION && value.type != VAL_CLASS) {
        mx_error_set(in, MX_ERR_RUNTIME, node->line, "Value is not callable");
        return MX_ERR_RUNTIME;
    }
    out->kind = 0;
    out->fn = value;
    out->self = mx_nil();
    return MX_OK;
}

static int invoke_callee(Interp *in, Callee *callee, Arg **args, int argc, Env *env, Value *out) {
    if (callee->kind == 2) {
        Value *values = (Value *)mx_calloc((size_t)(argc > 0 ? argc : 1), sizeof(Value));
        for (int i = 0; i < argc; i++) {
            int st = arg_value(in, args[i], env, &values[i]);
            if (st != MX_OK) return st;
        }
        return mx_builtin_method(in, callee->target, callee->name, argc, values,
                                 callee->target, out);
    }
    return call_with_args(in, callee->fn, args, argc, env, callee->self, out);
}

static int eval_call(Interp *in, Expr *e, Env *env, Value *out) {
    Callee callee;
    int st = resolve_callee(in, e->callee, env, &callee);
    if (st != MX_OK) return st;
    return invoke_callee(in, &callee, e->args, e->arg_count, env, out);
}

static int eval_pipe(Interp *in, Expr *e, Env *env, Value *out) {
    Value left;
    int st = eval_expr(in, e->left, env, &left);
    if (st != MX_OK) return st;

    Expr *right = e->right;
    Callee callee;
    Arg **args = NULL;
    int argc = 0;

    if (right->type == EXPR_CALL) {
        args = right->args;
        argc = right->arg_count;
        st = resolve_callee(in, right->callee, env, &callee);
    } else {
        Arg **one = (Arg **)mx_calloc(1, sizeof(Arg *));
        one[0] = (Arg *)mx_calloc(1, sizeof(Arg));
        args = one;
        argc = 0;
        st = resolve_callee(in, right, env, &callee);
    }
    if (st != MX_OK) return st;

    /* 管道：左值作为第一个实参 */
    if (callee.kind == 2) {
        Value *values = (Value *)mx_calloc((size_t)(argc + 1), sizeof(Value));
        values[0] = left;
        for (int i = 0; i < argc; i++) {
            st = arg_value(in, args[i], env, &values[i + 1]);
            if (st != MX_OK) return st;
        }
        return mx_builtin_method(in, callee.target, callee.name, argc + 1, values,
                                 callee.target, out);
    }

    /* 左值作为第一个位置实参传入 */
    Value *values = (Value *)mx_calloc((size_t)(argc + 1), sizeof(Value));
    values[0] = left;
    for (int i = 0; i < argc; i++) {
        st = arg_value(in, args[i], env, &values[i + 1]);
        if (st != MX_OK) return st;
    }
    return mx_call_value(in, callee.fn, argc + 1, values, callee.self, out);
}

/* ---------------------- 赋值 ---------------------- */

static int assign_to(Interp *in, Expr *target, Value value, Env *env, int line) {
    switch (target->type) {
        case EXPR_IDENT: {
            int r = env_set(env, target->string, value);
            if (r == 0) {
                mx_error_set(in, MX_ERR_RUNTIME, line, "Undefined variable: %s", target->string);
                return MX_ERR_RUNTIME;
            }
            if (r == -1) {
                mx_error_set(in, MX_ERR_RUNTIME, line,
                             "Cannot assign to constant \"%s\"", target->string);
                return MX_ERR_RUNTIME;
            }
            return MX_OK;
        }
        case EXPR_MEMBER: {
            Value obj;
            int st = eval_expr(in, target->object, env, &obj);
            if (st != MX_OK) return st;
            if (obj.type == VAL_INSTANCE) {
                InstanceObj *inst = (InstanceObj *)obj.as.obj;
                int idx = instance_field_index(inst->klass, target->name);
                if (idx < 0) {
                    mx_error_set(in, MX_ERR_RUNTIME, line,
                                 "Instance of %s has no field \"%s\"", inst->klass->name,
                                 target->name);
                    return MX_ERR_RUNTIME;
                }
                mx_release_if_distinct(inst->fields[idx], value);  /* 旧字段值失去引用 */
                inst->fields[idx] = value;
                return MX_OK;
            }
            if (obj.type == VAL_MAP) {
                mx_map_set(obj, target->name, value);
                return MX_OK;
            }
            mx_error_set(in, MX_ERR_RUNTIME, line, "Cannot set member on %s", mx_type_name(obj));
            return MX_ERR_RUNTIME;
        }
        case EXPR_INDEX: {
            Value obj;
            int st = eval_expr(in, target->object, env, &obj);
            if (st != MX_OK) return st;
            Value index;
            st = eval_expr(in, target->index, env, &index);
            if (st != MX_OK) return st;
            if (obj.type == VAL_LIST) {
                if (index.type != VAL_NUMBER) {
                    mx_error_set(in, MX_ERR_RUNTIME, line, "List index must be a number");
                    return MX_ERR_RUNTIME;
                }
                int idx = (int)index.as.number;
                ListObj *l = (ListObj *)obj.as.obj;
                if (idx < 0) idx += l->count;
                if (idx < 0 || idx >= l->count) {
                    mx_error_set(in, MX_ERR_RUNTIME, line, "List index out of range: %d", idx);
                    return MX_ERR_RUNTIME;
                }
                l->items[idx] = value;
                return MX_OK;
            }
            if (obj.type == VAL_MAP) {
                char *key = NULL;
                if (index.type == VAL_STRING) {
                    key = ((StringObj *)index.as.obj)->chars;
                } else if (index.type == VAL_NUMBER) {
                    StrBuf sb;
                    sb_init(&sb);
                    mx_to_string(index, &sb);
                    key = sb.data;
                } else {
                    mx_error_set(in, MX_ERR_RUNTIME, line, "Map key must be a string");
                    return MX_ERR_RUNTIME;
                }
                mx_map_set(obj, key, value);
                return MX_OK;
            }
            if (obj.type == VAL_MATRIX) {
                if (index.type != VAL_NUMBER) {
                    mx_error_set(in, MX_ERR_RUNTIME, line, "Matrix index must be a number");
                    return MX_ERR_RUNTIME;
                }
                MatrixObj *m = (MatrixObj *)obj.as.obj;
                int row = (int)index.as.number;
                if (row < 0) row += m->rows;
                if (row < 0 || row >= m->rows) {
                    mx_error_set(in, MX_ERR_RUNTIME, line, "Matrix row out of range: %d", row);
                    return MX_ERR_RUNTIME;
                }
                Value col_value;
                st = eval_expr(in, target->index, env, &col_value);
                if (st != MX_OK) return st;
                mx_error_set(in, MX_ERR_RUNTIME, line, "Matrix cells need matrix.set(row, col, value)");
                return MX_ERR_RUNTIME;
            }
            mx_error_set(in, MX_ERR_RUNTIME, line, "Cannot index-assign %s", mx_type_name(obj));
            return MX_ERR_RUNTIME;
        }
        default:
            mx_error_set(in, MX_ERR_RUNTIME, line, "Invalid assignment target");
            return MX_ERR_RUNTIME;
    }
}

/* ---------------------- 表达式求值 ---------------------- */

static int eval_template(Interp *in, Expr *e, Env *env, Value *out) {
    StrBuf sb;
    sb_init(&sb);
    for (int i = 0; i < e->part_count; i++) {
        if (e->parts[i].type == TP_TEXT) {
            sb_puts(&sb, e->parts[i].text);
            continue;
        }
        Expr *sub = e->part_exprs[i];
        if (!sub) continue;
        Value value;
        int st = eval_expr(in, sub, env, &value);
        if (st != MX_OK) return st;
        if (value.type == VAL_STRING) {
            sb_puts(&sb, ((StringObj *)value.as.obj)->chars);
        } else {
            mx_to_string(value, &sb);
        }
    }
    *out = mx_string_n(sb.data, sb.len);
    return MX_OK;
}

static int eval_match(Interp *in, Expr *e, Env *env, Value *out) {
    Value subject;
    int st = eval_expr(in, e->left, env, &subject);
    if (st != MX_OK) return st;

    for (int i = 0; i < e->case_count; i++) {
        MatchCase *branch = &e->cases[i];
        Env *scope = env_new(env);
        int matched = 0;
        st = match_pattern(in, branch->pattern, subject, scope, &matched);
        if (st != MX_OK) return st;
        if (!matched) continue;
        if (branch->guard) {
            Value guard_value;
            st = eval_expr(in, branch->guard, scope, &guard_value);
            if (st != MX_OK) return st;
            if (!mx_truthy(guard_value)) continue;
        }
        if (branch->is_block) {
            return exec_block(in, branch->block, scope, out);
        }
        return eval_expr(in, branch->body, scope, out);
    }

    StrBuf sb;
    sb_init(&sb);
    mx_to_string(subject, &sb);
    mx_error_set(in, MX_ERR_RUNTIME, e->line, "No match found for value: %s", sb.data);
    return MX_ERR_RUNTIME;
}

static int eval_expr(Interp *in, Expr *e, Env *env, Value *out) {
    if (!e) {
        *out = mx_nil();
        return MX_OK;
    }

    switch (e->type) {
        case EXPR_NUMBER:
            *out = mx_number(e->number);
            return MX_OK;
        case EXPR_STRING:
            *out = mx_string(e->string);
            return MX_OK;
        case EXPR_BOOL:
            *out = mx_bool(e->boolean);
            return MX_OK;
        case EXPR_NIL:
            *out = mx_nil();
            return MX_OK;
        case EXPR_THIS: {
            Value value;
            if (!env_get(env, "this", &value)) {
                mx_error_set(in, MX_ERR_RUNTIME, e->line, "\"this\" is only available inside methods");
                return MX_ERR_RUNTIME;
            }
            *out = value;
            return MX_OK;
        }
        case EXPR_SUPER:
            mx_error_set(in, MX_ERR_RUNTIME, e->line,
                         "\"super\" must be followed by \".\" (e.g. super.method())");
            return MX_ERR_RUNTIME;
        case EXPR_IDENT: {
            Value value;
            if (!env_get(env, e->string, &value)) {
                mx_error_set(in, MX_ERR_RUNTIME, e->line, "Undefined variable: %s", e->string);
                return MX_ERR_RUNTIME;
            }
            *out = value;
            return MX_OK;
        }
        case EXPR_GROUP:
            return eval_expr(in, e->left, env, out);
        case EXPR_LIST: {
            Value list = mx_new_list();
            for (int i = 0; i < e->item_count; i++) {
                Value item;
                int st = eval_expr(in, e->items[i], env, &item);
                if (st != MX_OK) return st;
                mx_list_push(list, item);
            }
            *out = list;
            return MX_OK;
        }
        case EXPR_MAP: {
            Value map = mx_new_map();
            for (int i = 0; i < e->map_count; i++) {
                Value value;
                int st = eval_expr(in, e->map_values[i], env, &value);
                if (st != MX_OK) return st;
                mx_map_set(map, e->map_keys[i], value);
            }
            *out = map;
            return MX_OK;
        }
        case EXPR_TEMPLATE:
            return eval_template(in, e, env, out);
        case EXPR_UNARY: {
            Value arg;
            int st = eval_expr(in, e->left, env, &arg);
            if (st != MX_OK) return st;
            if (e->op == '-') {
                if (arg.type != VAL_NUMBER) {
                    mx_error_set(in, MX_ERR_RUNTIME, e->line, "Cannot negate %s", mx_type_name(arg));
                    return MX_ERR_RUNTIME;
                }
                *out = mx_number(-arg.as.number);
                return MX_OK;
            }
            *out = mx_bool(!mx_truthy(arg));
            return MX_OK;
        }
        case EXPR_BINARY: {
            Value left, right;
            int st = eval_expr(in, e->left, env, &left);
            if (st != MX_OK) return st;
            st = eval_expr(in, e->right, env, &right);
            if (st != MX_OK) return st;
            return binary_op(in, e->binop, left, right, e->line, out);
        }
        case EXPR_LOGICAL: {
            Value left;
            int st = eval_expr(in, e->left, env, &left);
            if (st != MX_OK) return st;
            if (strcmp(e->binop, "and") == 0) {
                if (!mx_truthy(left)) {
                    *out = mx_bool(0);
                    return MX_OK;
                }
                Value right;
                st = eval_expr(in, e->right, env, &right);
                if (st != MX_OK) return st;
                *out = mx_bool(mx_truthy(right));
                return MX_OK;
            }
            if (mx_truthy(left)) {
                *out = mx_bool(1);
                return MX_OK;
            }
            Value right;
            st = eval_expr(in, e->right, env, &right);
            if (st != MX_OK) return st;
            *out = mx_bool(mx_truthy(right));
            return MX_OK;
        }
        case EXPR_NULLISH: {
            Value left;
            int st = eval_expr(in, e->left, env, &left);
            if (st != MX_OK) return st;
            if (left.type == VAL_NIL) {
                return eval_expr(in, e->right, env, out);
            }
            *out = left;
            return MX_OK;
        }
        case EXPR_PIPE:
            return eval_pipe(in, e, env, out);
        case EXPR_ASSIGN: {
            Value value;
            int st = eval_expr(in, e->assign_value, env, &value);
            if (st != MX_OK) return st;
            if (strcmp(e->assign_op, "=") != 0) {
                Value current;
                st = eval_expr(in, e->target, env, &current);
                if (st != MX_OK) return st;
                char op[3];
                op[0] = e->assign_op[0];
                op[1] = '\0';
                st = binary_op(in, op, current, value, e->line, &value);
                if (st != MX_OK) return st;
            }
            st = assign_to(in, e->target, value, env, e->line);
            if (st != MX_OK) return st;
            *out = value;
            return MX_OK;
        }
        case EXPR_MEMBER:
            return eval_member(in, e, env, out);
        case EXPR_INDEX:
            return eval_index(in, e, env, out);
        case EXPR_CALL:
            return eval_call(in, e, env, out);
        case EXPR_MATCH:
            return eval_match(in, e, env, out);
        case EXPR_NEW: {
            Value cls;
            if (!env_get(env, e->class_name, &cls)) {
                mx_error_set(in, MX_ERR_RUNTIME, e->line, "Undefined class: %s", e->class_name);
                return MX_ERR_RUNTIME;
            }
            if (cls.type != VAL_CLASS) {
                mx_error_set(in, MX_ERR_RUNTIME, e->line, "%s is not a class", e->class_name);
                return MX_ERR_RUNTIME;
            }
            ClassObj *klass = (ClassObj *)cls.as.obj;
            return instantiate_class(in, klass, e->args, e->arg_count, env, out);
        }
        case EXPR_LAMBDA: {
            FunctionObj *fn = (FunctionObj *)mx_calloc(1, sizeof(FunctionObj));
            fn->type = OBJ_FUNCTION;
            fn->name = mx_strdup("anonymous");
            fn->is_native = 0;
            fn->params = e->params;
            fn->param_count = e->param_count;
            fn->body = e->body_block;
            fn->expr_body = e->body_expr;
            fn->is_block = e->is_block;
            fn->closure = env;
            fn->ret_type = e->ret_type;
            fn->ref_count = 1;
            out->type = VAL_FUNCTION;
            out->as.obj = (Obj *)fn;
            mx_gc_track(*out);
            return MX_OK;
        }
    }

    mx_error_set(in, MX_ERR_RUNTIME, e->line, "Unsupported expression");
    return MX_ERR_RUNTIME;
}

/* ---------------------- 语句执行 ---------------------- */

static int exec_stmt(Interp *in, Stmt *s, Env *env, Value *out) {
    switch (s->type) {
        case STMT_VAR: {
            Value value = mx_nil();
            if (s->init) {
                int st = eval_expr(in, s->init, env, &value);
                if (st != MX_OK) return st;
            }
            if (s->type_ann && !mx_check_type(s->type_ann, value)) {
                mx_error_set(in, MX_ERR_RUNTIME, s->line, "%s expects %s but got %s",
                             s->name, s->type_ann, mx_type_name(value));
                return MX_ERR_RUNTIME;
            }
            if (s->is_const) env_define_const(env, s->name, value);
            else env_define(env, s->name, value);
            *out = mx_nil();
            return MX_OK;
        }
        case STMT_FN: {
            FunctionObj *fn = (FunctionObj *)mx_calloc(1, sizeof(FunctionObj));
            fn->type = OBJ_FUNCTION;
            fn->name = s->name;
            fn->params = s->params;
            fn->param_count = s->param_count;
            fn->body = s->body;
            fn->is_block = 1;
            fn->closure = env;
            fn->ret_type = s->ret_type;
            fn->ref_count = 1;
            Value value;
            value.type = VAL_FUNCTION;
            value.as.obj = (Obj *)fn;
            mx_gc_track(value);
            env_define(env, s->name, value);
            *out = mx_nil();
            return MX_OK;
        }
        case STMT_CLASS: {
            ClassObj *cls = (ClassObj *)mx_calloc(1, sizeof(ClassObj));
            cls->type = OBJ_CLASS;
            cls->name = s->name;
            cls->fields = s->fields;
            cls->field_count = s->field_count;
            cls->env = env;
            cls->methods = (FunctionObj **)mx_calloc(
                (size_t)(s->method_count > 0 ? s->method_count : 1), sizeof(FunctionObj *));
            cls->method_count = s->method_count;
            for (int i = 0; i < s->method_count; i++) {
                MethodDef *def = s->methods[i];
                FunctionObj *fn = (FunctionObj *)mx_calloc(1, sizeof(FunctionObj));
                fn->type = OBJ_FUNCTION;
                fn->name = def->name;
                fn->params = def->params;
                fn->param_count = def->param_count;
                fn->body = def->body;
                fn->is_block = 1;
                fn->closure = env;
                fn->ret_type = def->ret_type;
                fn->owner = cls;
                fn->ref_count = 1;
                Value mv;
                mv.type = VAL_FUNCTION;
                mv.as.obj = (Obj *)fn;
                mx_gc_track(mv);
                cls->methods[i] = fn;
            }
            /* 解析父类（class A extends B） */
            if (s->super_name) {
                Value super_val;
                if (env_get(env, s->super_name, &super_val) != 1 ||
                    super_val.type != VAL_CLASS) {
                    mx_error_set(in, MX_ERR_PARSE, s->line,
                                 "Unknown base class \"%s\"", s->super_name);
                    return MX_ERR_PARSE;
                }
                cls->super = (ClassObj *)super_val.as.obj;
            }
            cls->ref_count = 1;
            Value value;
            value.type = VAL_CLASS;
            value.as.obj = (Obj *)cls;
            mx_gc_track(value);
            env_define(env, s->name, value);
            *out = mx_nil();
            return MX_OK;
        }
        case STMT_EXPR:
            return eval_expr(in, s->expr, env, out);
        case STMT_BLOCK: {
            Env *scope = env_new(env);
            return exec_block(in, s, scope, out);
        }
        case STMT_IF: {
            Value test;
            int st = eval_expr(in, s->test, env, &test);
            if (st != MX_OK) return st;
            if (mx_truthy(test)) return exec_block(in, s->consequent, env_new(env), out);
            if (s->alternate) {
                if (s->alternate->type == STMT_IF) return exec_stmt(in, s->alternate, env, out);
                return exec_block(in, s->alternate, env_new(env), out);
            }
            *out = mx_nil();
            return MX_OK;
        }
        case STMT_WHILE: {
            for (;;) {
                Value test;
                int st = eval_expr(in, s->test, env, &test);
                if (st != MX_OK) return st;
                if (!mx_truthy(test)) break;
                st = exec_block(in, s->body, env_new(env), out);
                if (st == MX_FLOW_BREAK) break;
                if (st == MX_FLOW_CONTINUE) continue;
                if (st != MX_OK) return st;
            }
            *out = mx_nil();
            return MX_OK;
        }
        case STMT_FOR: {
            Value iterable;
            int st = eval_expr(in, s->iterable, env, &iterable);
            if (st != MX_OK) return st;
            Value items = mx_new_list();
            if (iterable.type == VAL_LIST) {
                items = iterable;
            } else if (iterable.type == VAL_STRING) {
                StringObj *str = (StringObj *)iterable.as.obj;
                for (size_t i = 0; i < str->length; i++) {
                    mx_list_push(items, mx_string_n(str->chars + i, 1));
                }
            } else if (iterable.type == VAL_MAP) {
                MapObj *m = (MapObj *)iterable.as.obj;
                for (int i = 0; i < m->count; i++) {
                    Value pair = mx_new_list();
                    mx_list_push(pair, mx_string(m->entries[i].key));
                    mx_list_push(pair, m->entries[i].value);
                    mx_list_push(items, pair);
                }
            } else if (iterable.type == VAL_MATRIX) {
                MatrixObj *m = (MatrixObj *)iterable.as.obj;
                for (int r = 0; r < m->rows; r++) {
                    Value row = mx_new_list();
                    for (int c = 0; c < m->cols; c++) {
                        mx_list_push(row, mx_number(m->data[r * m->cols + c]));
                    }
                    mx_list_push(items, row);
                }
            } else {
                mx_error_set(in, MX_ERR_RUNTIME, s->line, "%s is not iterable",
                             mx_type_name(iterable));
                return MX_ERR_RUNTIME;
            }

            ListObj *list = (ListObj *)items.as.obj;
            for (int i = 0; i < list->count; i++) {
                Env *scope = env_new(env);
                int matched = 0;
                st = match_pattern(in, s->target, list->items[i], scope, &matched);
                if (st != MX_OK) return st;
                if (!matched) {
                    mx_error_set(in, MX_ERR_RUNTIME, s->line, "Loop target does not match value");
                    return MX_ERR_RUNTIME;
                }
                st = exec_block(in, s->body, scope, out);
                if (st == MX_FLOW_BREAK) break;
                if (st == MX_FLOW_CONTINUE) continue;
                if (st != MX_OK) return st;
            }
            *out = mx_nil();
            return MX_OK;
        }
        case STMT_RETURN: {
            Value value = mx_nil();
            if (s->value) {
                int st = eval_expr(in, s->value, env, &value);
                if (st != MX_OK) return st;
            }
            *out = value;
            return MX_FLOW_RETURN;
        }
        case STMT_BREAK:
            *out = mx_nil();
            return MX_FLOW_BREAK;
        case STMT_CONTINUE:
            *out = mx_nil();
            return MX_FLOW_CONTINUE;
        case STMT_THROW: {
            Value value;
            int st = eval_expr(in, s->value, env, &value);
            if (st != MX_OK) return st;
            in->err.status = MX_ERR_THROW;
            in->err.value = value;
            in->err.line = s->line;
            snprintf(in->err.message, sizeof(in->err.message), "Uncaught exception");
            return MX_ERR_THROW;
        }
        case STMT_TRY: {
            Value result = mx_nil();
            int st = exec_block(in, s->block, env_new(env), &result);
            if (st == MX_OK) {
                if (s->finalizer) {
                    Value ignored;
                    int fst = exec_block(in, s->finalizer, env_new(env), &ignored);
                    if (fst != MX_OK) return fst;
                }
                *out = result;
                return MX_OK;
            }
            if (st == MX_ERR_THROW || st == MX_ERR_RUNTIME) {
                Value caught = in->err.value;
                if (st == MX_ERR_RUNTIME) {
                    caught = mx_error_value(in->err.message, "Error", in->err.line);
                }
                in->err.status = MX_OK;
                in->err.message[0] = '\0';
                if (s->handler) {
                    Env *scope = env_new(env);
                    if (s->param) env_define(scope, s->param, caught);
                    int hst = exec_block(in, s->handler, scope, &result);
                    if (s->finalizer) {
                        Value ignored;
                        int fst = exec_block(in, s->finalizer, env_new(env), &ignored);
                        if (fst != MX_OK) return fst;
                    }
                    if (hst != MX_OK) return hst;
                    *out = result;
                    return MX_OK;
                }
                if (s->finalizer) {
                    Value ignored;
                    int fst = exec_block(in, s->finalizer, env_new(env), &ignored);
                    if (fst != MX_OK) return fst;
                }
                if (st == MX_ERR_THROW) {
                    in->err.status = MX_ERR_THROW;
                    in->err.value = caught;
                }
                return st;
            }
            /* 控制流（return/break/continue）也要执行 finally */
            if (s->finalizer) {
                Value ignored;
                int fst = exec_block(in, s->finalizer, env_new(env), &ignored);
                if (fst != MX_OK) return fst;
            }
            *out = result;
            return st;
        }
        case STMT_IMPORT: {
            in->err.status = MX_OK;
            Value ns = mx_load_module(in, s->source, in->current_file);
            if (in->err.status != MX_OK) return in->err.status;
            const char *name = s->alias;
            char *derived = NULL;
            if (!name) {
                derived = mx_strdup(s->source);
                char *slash = strrchr(derived, '/');
                char *base = slash ? slash + 1 : derived;
                char *dot = strrchr(base, '.');
                if (dot) *dot = '\0';
                name = base;
            }
            env_define(env, name, ns);
            *out = mx_nil();
            return MX_OK;
        }
    }

    mx_error_set(in, MX_ERR_RUNTIME, s->line, "Unsupported statement");
    return MX_ERR_RUNTIME;
}

static int exec_block(Interp *in, Stmt *block, Env *env, Value *out) {
    Value last = mx_nil();
    if (!block) {
        *out = last;
        return MX_OK;
    }
    for (int i = 0; i < block->stmt_count; i++) {
        Value value = mx_nil();
        int st = exec_stmt(in, block->stmts[i], env, &value);
        if (st != MX_OK) {
            *out = value;
            return st;
        }
        last = value;
    }
    *out = last;
    return MX_OK;
}

int mx_exec_block(Interp *in, Stmt *block, Env *env, Value *out) {
    return exec_block(in, block, env, out);
}

int mx_eval_expr(Interp *in, Expr *expr, Env *env, Value *out) {
    return eval_expr(in, expr, env, out);
}

/* ---------------------- 顶层入口 ---------------------- */

Interp *mx_interp_new(void) {
    Interp *in = (Interp *)mx_calloc(1, sizeof(Interp));
    in->globals = env_new(NULL);
    in->out = stdout;
    in->in = stdin;
    in->err.status = MX_OK;
    in->err.value = mx_nil();
    mx_install_builtins(in);
    return in;
}

void mx_interp_free(Interp *in) {
    if (!in) return;
    mx_modules_free(in);
}

int mx_run_source(Interp *in, const char *source, const char *filename, Value *out) {
    Program program;
    memset(&program, 0, sizeof(program));
    MxError err;
    memset(&err, 0, sizeof(err));
    err.value = mx_nil();
    in->err.status = MX_OK;

    int st = mx_parse(source, filename, &program, &err);
    if (st != MX_OK) {
        in->err = err;
        return st;
    }
    Env *scope = env_new(in->globals);
    Stmt block;
    memset(&block, 0, sizeof(block));
    block.type = STMT_BLOCK;
    block.stmts = program.body;
    block.stmt_count = program.count;
    return exec_block(in, &block, scope, out);
}
