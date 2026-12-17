/* ============================================================
 * src/value.c —— 值模型实现、分配器、字符串缓冲、矩阵运算
 * ============================================================ */
#include "mx.h"

#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------- 分配器 ---------------------- */
typedef struct AllocEntry {
    void *ptr;
    struct AllocEntry *next;
} AllocEntry;

static AllocEntry *g_allocs = NULL;

void *mx_alloc(size_t size) {
    AllocEntry *entry = (AllocEntry *)malloc(sizeof(AllocEntry));
    void *ptr = calloc(1, size ? size : 1);
    if (!entry || !ptr) {
        fprintf(stderr, "matrixlang: out of memory\n");
        exit(70);
    }
    entry->ptr = ptr;
    entry->next = g_allocs;
    g_allocs = entry;
    return ptr;
}

void *mx_calloc(size_t count, size_t size) {
    size_t total = count * size;
    return mx_alloc(total);
}

char *mx_strdup(const char *s) {
    if (!s) s = "";
    size_t n = strlen(s);
    char *copy = (char *)mx_alloc(n + 1);
    memcpy(copy, s, n + 1);
    return copy;
}

char *mx_strndup(const char *s, size_t n) {
    char *copy = (char *)mx_alloc(n + 1);
    if (n) memcpy(copy, s, n);
    copy[n] = '\0';
    return copy;
}

void mx_runtime_shutdown(void) {
    AllocEntry *entry = g_allocs;
    while (entry) {
        AllocEntry *next = entry->next;
        free(entry->ptr);
        free(entry);
        entry = next;
    }
    g_allocs = NULL;
}

/* ---------------------- 字符串缓冲 ---------------------- */
void sb_init(StrBuf *sb) {
    sb->cap = 64;
    sb->len = 0;
    sb->data = (char *)mx_alloc(sb->cap);
    sb->data[0] = '\0';
}

void sb_free(StrBuf *sb) {
    sb->data = NULL;
    sb->len = 0;
    sb->cap = 0;
}

static void sb_reserve(StrBuf *sb, size_t extra) {
    if (sb->len + extra + 1 <= sb->cap) return;
    size_t cap = sb->cap ? sb->cap : 64;
    while (cap < sb->len + extra + 1) cap *= 2;
    char *data = (char *)mx_alloc(cap);
    if (sb->len) memcpy(data, sb->data, sb->len);
    data[sb->len] = '\0';
    sb->data = data;
    sb->cap = cap;
}

void sb_putc(StrBuf *sb, char c) {
    sb_reserve(sb, 1);
    sb->data[sb->len++] = c;
    sb->data[sb->len] = '\0';
}

void sb_puts(StrBuf *sb, const char *s) {
    if (!s) return;
    size_t n = strlen(s);
    sb_reserve(sb, n);
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
}

void sb_printf(StrBuf *sb, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    va_list copy;
    va_copy(copy, args);
    int needed = vsnprintf(NULL, 0, fmt, copy);
    va_end(copy);
    if (needed < 0) {
        va_end(args);
        return;
    }
    sb_reserve(sb, (size_t)needed);
    vsnprintf(sb->data + sb->len, (size_t)needed + 1, fmt, args);
    sb->len += (size_t)needed;
    va_end(args);
}

/* ---------------------- 值构造 ---------------------- */
Value mx_nil(void) {
    Value v;
    v.type = VAL_NIL;
    v.as.number = 0;
    return v;
}

Value mx_bool(int b) {
    Value v;
    v.type = VAL_BOOL;
    v.as.boolean = b ? 1 : 0;
    return v;
}

Value mx_number(double n) {
    Value v;
    v.type = VAL_NUMBER;
    v.as.number = n;
    return v;
}

Value mx_string_n(const char *s, size_t len) {
    StringObj *obj = (StringObj *)mx_alloc(sizeof(StringObj));
    obj->type = OBJ_STRING;
    obj->length = len;
    obj->chars = (char *)mx_alloc(len + 1);
    if (len) memcpy(obj->chars, s, len);
    obj->chars[len] = '\0';
    Value v;
    v.type = VAL_STRING;
    v.as.obj = (Obj *)obj;
    return v;
}

Value mx_string(const char *s) {
    return mx_string_n(s, s ? strlen(s) : 0);
}

Value mx_new_list(void) {
    ListObj *obj = (ListObj *)mx_alloc(sizeof(ListObj));
    obj->type = OBJ_LIST;
    obj->count = 0;
    obj->capacity = 0;
    obj->items = NULL;
    Value v;
    v.type = VAL_LIST;
    v.as.obj = (Obj *)obj;
    return v;
}

Value mx_new_map(void) {
    MapObj *obj = (MapObj *)mx_alloc(sizeof(MapObj));
    obj->type = OBJ_MAP;
    obj->count = 0;
    obj->capacity = 0;
    obj->entries = NULL;
    Value v;
    v.type = VAL_MAP;
    v.as.obj = (Obj *)obj;
    return v;
}

Value mx_new_matrix(int rows, int cols) {
    MatrixObj *obj = (MatrixObj *)mx_alloc(sizeof(MatrixObj));
    obj->type = OBJ_MATRIX;
    obj->rows = rows;
    obj->cols = cols;
    obj->data = (double *)mx_calloc((size_t)rows * (size_t)cols + 1, sizeof(double));
    Value v;
    v.type = VAL_MATRIX;
    v.as.obj = (Obj *)obj;
    return v;
}

Value mx_error_value(const char *message, const char *name, int line) {
    Value map = mx_new_map();
    mx_map_set(map, "message", mx_string(message ? message : "error"));
    mx_map_set(map, "name", mx_string(name ? name : "Error"));
    if (line > 0) mx_map_set(map, "line", mx_number((double)line));
    return map;
}

/* ---------------------- 值查询 ---------------------- */
const char *mx_type_name(Value v) {
    switch (v.type) {
        case VAL_NIL: return "null";
        case VAL_BOOL: return "boolean";
        case VAL_NUMBER: return "number";
        case VAL_STRING: return "string";
        case VAL_LIST: return "list";
        case VAL_MAP: return "map";
        case VAL_MATRIX: return "matrix";
        case VAL_FUNCTION: return "function";
        case VAL_CLASS: return "class";
        case VAL_INSTANCE: return "instance";
        default: return "unknown";
    }
}

int mx_truthy(Value v) {
    switch (v.type) {
        case VAL_NIL: return 0;
        case VAL_BOOL: return v.as.boolean != 0;
        case VAL_NUMBER: return v.as.number != 0.0;
        case VAL_STRING: {
            StringObj *s = (StringObj *)v.as.obj;
            return s->length > 0;
        }
        default: return 1;
    }
}

int mx_equals(Value a, Value b) {
    if (a.type != b.type) return 0;
    switch (a.type) {
        case VAL_NIL: return 1;
        case VAL_BOOL: return a.as.boolean == b.as.boolean;
        case VAL_NUMBER: return a.as.number == b.as.number;
        case VAL_STRING: {
            StringObj *x = (StringObj *)a.as.obj;
            StringObj *y = (StringObj *)b.as.obj;
            if (x == y) return 1;
            if (x->length != y->length) return 0;
            return memcmp(x->chars, y->chars, x->length) == 0;
        }
        case VAL_LIST: {
            ListObj *x = (ListObj *)a.as.obj;
            ListObj *y = (ListObj *)b.as.obj;
            if (x == y) return 1;
            if (x->count != y->count) return 0;
            for (int i = 0; i < x->count; i++) {
                if (!mx_equals(x->items[i], y->items[i])) return 0;
            }
            return 1;
        }
        case VAL_MAP: {
            MapObj *x = (MapObj *)a.as.obj;
            MapObj *y = (MapObj *)b.as.obj;
            if (x == y) return 1;
            if (x->count != y->count) return 0;
            for (int i = 0; i < x->count; i++) {
                Value other;
                if (!mx_map_has(b, x->entries[i].key)) return 0;
                other = mx_map_get(b, x->entries[i].key);
                if (!mx_equals(x->entries[i].value, other)) return 0;
            }
            return 1;
        }
        case VAL_MATRIX: {
            MatrixObj *x = (MatrixObj *)a.as.obj;
            MatrixObj *y = (MatrixObj *)b.as.obj;
            if (x == y) return 1;
            if (x->rows != y->rows || x->cols != y->cols) return 0;
            for (int i = 0; i < x->rows * x->cols; i++) {
                if (x->data[i] != y->data[i]) return 0;
            }
            return 1;
        }
        case VAL_FUNCTION:
        case VAL_CLASS:
        case VAL_INSTANCE:
            return a.as.obj == b.as.obj;
        default:
            return 0;
    }
}

/* ---------------------- 显示 ---------------------- */
static void sb_number(StrBuf *sb, double n) {
    if (n == floor(n) && fabs(n) < 1e15) {
        sb_printf(sb, "%.0f", n);
    } else {
        char tmp[64];
        snprintf(tmp, sizeof(tmp), "%.12g", n);
        sb_puts(sb, tmp);
    }
}

void mx_to_string(Value v, StrBuf *sb) {
    switch (v.type) {
        case VAL_NIL: sb_puts(sb, "null"); break;
        case VAL_BOOL: sb_puts(sb, v.as.boolean ? "true" : "false"); break;
        case VAL_NUMBER: sb_number(sb, v.as.number); break;
        case VAL_STRING: {
            StringObj *s = (StringObj *)v.as.obj;
            sb_puts(sb, s->chars);
            break;
        }
        case VAL_LIST: {
            ListObj *l = (ListObj *)v.as.obj;
            sb_putc(sb, '[');
            for (int i = 0; i < l->count; i++) {
                if (i) sb_puts(sb, ", ");
                mx_to_string(l->items[i], sb);
            }
            sb_putc(sb, ']');
            break;
        }
        case VAL_MAP: {
            MapObj *m = (MapObj *)v.as.obj;
            sb_putc(sb, '{');
            for (int i = 0; i < m->count; i++) {
                if (i) sb_puts(sb, ", ");
                sb_puts(sb, m->entries[i].key);
                sb_puts(sb, ": ");
                mx_to_string(m->entries[i].value, sb);
            }
            sb_putc(sb, '}');
            break;
        }
        case VAL_MATRIX: {
            MatrixObj *m = (MatrixObj *)v.as.obj;
            sb_putc(sb, '[');
            for (int r = 0; r < m->rows; r++) {
                if (r) sb_puts(sb, ", ");
                sb_putc(sb, '[');
                for (int c = 0; c < m->cols; c++) {
                    if (c) sb_puts(sb, ", ");
                    sb_number(sb, m->data[r * m->cols + c]);
                }
                sb_putc(sb, ']');
            }
            sb_putc(sb, ']');
            break;
        }
        case VAL_FUNCTION: {
            FunctionObj *f = (FunctionObj *)v.as.obj;
            sb_printf(sb, "<fn %s>", f->name ? f->name : "anonymous");
            break;
        }
        case VAL_CLASS: {
            ClassObj *c = (ClassObj *)v.as.obj;
            sb_printf(sb, "<class %s>", c->name);
            break;
        }
        case VAL_INSTANCE: {
            InstanceObj *inst = (InstanceObj *)v.as.obj;
            sb_printf(sb, "<%s>", inst->klass->name);
            break;
        }
        default: sb_puts(sb, "unknown"); break;
    }
}

void mx_repr(Value v, StrBuf *sb) {
    if (v.type == VAL_STRING) {
        StringObj *s = (StringObj *)v.as.obj;
        sb_putc(sb, '"');
        for (size_t i = 0; i < s->length; i++) {
            char c = s->chars[i];
            if (c == '"' || c == '\\') {
                sb_putc(sb, '\\');
                sb_putc(sb, c);
            } else if (c == '\n') {
                sb_puts(sb, "\\n");
            } else if (c == '\t') {
                sb_puts(sb, "\\t");
            } else {
                sb_putc(sb, c);
            }
        }
        sb_putc(sb, '"');
        return;
    }
    mx_to_string(v, sb);
}

/* ---------------------- 列表 ---------------------- */
void mx_list_push(Value list, Value item) {
    ListObj *l = (ListObj *)list.as.obj;
    if (l->count >= l->capacity) {
        int cap = l->capacity ? l->capacity * 2 : 8;
        Value *items = (Value *)mx_calloc((size_t)cap, sizeof(Value));
        if (l->count) memcpy(items, l->items, (size_t)l->count * sizeof(Value));
        l->items = items;
        l->capacity = cap;
    }
    l->items[l->count++] = item;
}

int mx_list_get(Value list, int index, Value *out) {
    ListObj *l = (ListObj *)list.as.obj;
    if (index < 0) index += l->count;
    if (index < 0 || index >= l->count) return 0;
    *out = l->items[index];
    return 1;
}

void mx_list_set(Value list, int index, Value item) {
    ListObj *l = (ListObj *)list.as.obj;
    if (index < 0) index += l->count;
    if (index < 0 || index >= l->count) return;
    l->items[index] = item;
}

/* ---------------------- 映射 ---------------------- */
static MapEntry *map_find(MapObj *m, const char *key) {
    for (int i = 0; i < m->count; i++) {
        if (strcmp(m->entries[i].key, key) == 0) return &m->entries[i];
    }
    return NULL;
}

Value mx_map_get(Value map, const char *key) {
    MapObj *m = (MapObj *)map.as.obj;
    MapEntry *entry = map_find(m, key ? key : "");
    return entry ? entry->value : mx_nil();
}

void mx_map_set(Value map, const char *key, Value value) {
    MapObj *m = (MapObj *)map.as.obj;
    MapEntry *entry = map_find(m, key ? key : "");
    if (entry) {
        entry->value = value;
        return;
    }
    if (m->count >= m->capacity) {
        int cap = m->capacity ? m->capacity * 2 : 8;
        MapEntry *entries = (MapEntry *)mx_calloc((size_t)cap, sizeof(MapEntry));
        if (m->count) memcpy(entries, m->entries, (size_t)m->count * sizeof(MapEntry));
        m->entries = entries;
        m->capacity = cap;
    }
    m->entries[m->count].key = mx_strdup(key ? key : "");
    m->entries[m->count].value = value;
    m->count++;
}

int mx_map_has(Value map, const char *key) {
    return map_find((MapObj *)map.as.obj, key ? key : "") != NULL;
}

void mx_map_remove(Value map, const char *key) {
    MapObj *m = (MapObj *)map.as.obj;
    for (int i = 0; i < m->count; i++) {
        if (strcmp(m->entries[i].key, key ? key : "") == 0) {
            for (int j = i; j < m->count - 1; j++) {
                m->entries[j] = m->entries[j + 1];
            }
            m->count--;
            return;
        }
    }
}

/* ---------------------- 矩阵 ---------------------- */
double mx_matrix_get(Value m, int r, int c) {
    MatrixObj *obj = (MatrixObj *)m.as.obj;
    if (r < 0 || r >= obj->rows || c < 0 || c >= obj->cols) return 0.0;
    return obj->data[r * obj->cols + c];
}

void mx_matrix_set(Value m, int r, int c, double v) {
    MatrixObj *obj = (MatrixObj *)m.as.obj;
    if (r < 0 || r >= obj->rows || c < 0 || c >= obj->cols) return;
    obj->data[r * obj->cols + c] = v;
}

Value mx_matrix_add(Value a, Value b) {
    MatrixObj *x = (MatrixObj *)a.as.obj;
    MatrixObj *y = (MatrixObj *)b.as.obj;
    Value result = mx_new_matrix(x->rows, x->cols);
    MatrixObj *out = (MatrixObj *)result.as.obj;
    for (int i = 0; i < x->rows * x->cols; i++) {
        out->data[i] = x->data[i] + y->data[i];
    }
    return result;
}

Value mx_matrix_mul(Value a, Value b) {
    MatrixObj *x = (MatrixObj *)a.as.obj;
    MatrixObj *y = (MatrixObj *)b.as.obj;
    Value result = mx_new_matrix(x->rows, y->cols);
    MatrixObj *out = (MatrixObj *)result.as.obj;
    for (int r = 0; r < x->rows; r++) {
        for (int c = 0; c < y->cols; c++) {
            double sum = 0.0;
            for (int k = 0; k < x->cols; k++) {
                sum += x->data[r * x->cols + k] * y->data[k * y->cols + c];
            }
            out->data[r * y->cols + c] = sum;
        }
    }
    return result;
}

Value mx_matrix_transpose(Value m) {
    MatrixObj *x = (MatrixObj *)m.as.obj;
    Value result = mx_new_matrix(x->cols, x->rows);
    MatrixObj *out = (MatrixObj *)result.as.obj;
    for (int r = 0; r < x->rows; r++) {
        for (int c = 0; c < x->cols; c++) {
            out->data[c * x->rows + r] = x->data[r * x->cols + c];
        }
    }
    return result;
}
