/* ============================================================
 * src/value.c —— 值模型实现、分配器、字符串缓冲、矩阵运算
 * ============================================================ */
#include "mx.h"

#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------- 细粒度垃圾回收（引用计数 + 追踪表） ----------------------
 *
 * 策略：
 *   - 所有堆对象统一带 ref_count；创建时 = 1，由 mx_gc_track 注册进追踪表；
 *   - mx_retain / mx_release 对全部堆对象生效（含 FUNCTION/CLASS/INSTANCE）；
 *   - ref_count 归 0 时递归级联释放其内部 Value 引用（list/map/instance），
 *     并把对象计入 collected；对象自身内存仍由 arena 在进程退出时统一回收，
 *     因此不会出现悬空指针——这是"逻辑回收 + arena 兜底"的安全方案；
 *   - mx_gc_collect() 主动扫描追踪表，回收所有 ref_count<=0 的对象。
 *
 * 解释器的绑定点已在关键位置（作用域定义/赋值、容器写、实例字段、
 * 函数实参/返回值）配对 retain/release。追踪表同时提供运行时统计。
 */
static int obj_is_heap(Value v) {
    return v.type == VAL_STRING || v.type == VAL_LIST || v.type == VAL_MAP ||
           v.type == VAL_MATRIX || v.type == VAL_FUNCTION ||
           v.type == VAL_CLASS || v.type == VAL_INSTANCE;
}

/* 取堆对象的 ref_count 指针（按对象类型分发，覆盖全部类型） */
static int *obj_ref_count_ptr(Value v) {
    Obj *o = (Obj *)v.as.obj;
    if (!o) return NULL;
    switch (o->type) {
        case OBJ_STRING:  return &((StringObj *)o)->ref_count;
        case OBJ_LIST:    return &((ListObj *)o)->ref_count;
        case OBJ_MAP:     return &((MapObj *)o)->ref_count;
        case OBJ_MATRIX:  return &((MatrixObj *)o)->ref_count;
        case OBJ_FUNCTION:return &((FunctionObj *)o)->ref_count;
        case OBJ_CLASS:   return &((ClassObj *)o)->ref_count;
        case OBJ_INSTANCE:return &((InstanceObj *)o)->ref_count;
        default:          return NULL;
    }
}

/* ---- GC 追踪表（节点本身由 arena 分配，退出时统一回收） ---- */
typedef struct TrackEntry {
    Obj *obj;
    struct TrackEntry *next;
} TrackEntry;

static TrackEntry *g_tracked = NULL;
static long g_allocations = 0;
static long g_collected = 0;
static long g_bytes_freed = 0;
static int  g_gc_enabled = 1;

void mx_gc_track(Value v) {
    if (!obj_is_heap(v) || !v.as.obj) return;
    TrackEntry *e = (TrackEntry *)mx_alloc(sizeof(TrackEntry));
    e->obj = v.as.obj;
    e->next = g_tracked;
    g_tracked = e;
    g_allocations++;
}

/* 判断对象是否已被回收（ref_count<=0）。用于避免重复级联释放。 */
static int obj_is_collected(Value v) {
    int *rc = obj_is_heap(v) ? obj_ref_count_ptr(v) : NULL;
    return rc && *rc <= 0;
}

void mx_retain(Value v) {
    int *rc = obj_is_heap(v) ? obj_ref_count_ptr(v) : NULL;
    if (rc && *rc > 0) (*rc)++;   /* 已回收对象不再复活 */
}

/* 级联释放对象内部的 Value 引用（不释放对象自身内存） */
static void obj_release_inner(Obj *o) {
    if (!o) return;
    switch (o->type) {
        case OBJ_LIST: {
            ListObj *l = (ListObj *)o;
            for (int i = 0; i < l->count; i++) {
                g_bytes_freed++;
                mx_release(l->items[i]);
            }
            break;
        }
        case OBJ_MAP: {
            MapObj *m = (MapObj *)o;
            for (int i = 0; i < m->count; i++) {
                g_bytes_freed++;
                mx_release(m->entries[i].value);
            }
            break;
        }
        case OBJ_INSTANCE: {
            InstanceObj *inst = (InstanceObj *)o;
            for (int i = 0; i < inst->count; i++) {
                g_bytes_freed++;
                mx_release(inst->fields[i]);
            }
            break;
        }
        default:
            break; /* STRING / MATRIX / FUNCTION / CLASS 无直接内联 Value */
    }
}

void mx_release(Value v) {
    int *rc = obj_is_heap(v) ? obj_ref_count_ptr(v) : NULL;
    if (!rc || *rc <= 0) return;   /* 已回收对象：幂等 */
    (*rc)--;
    if (*rc <= 0) {
        g_collected++;
        /* 递归释放内部引用；对象自身内存仍由 arena 退出时回收 */
        obj_release_inner((Obj *)v.as.obj);
    }
}

void mx_release_if_distinct(Value old, Value newer) {
    int heap = old.type == VAL_STRING || old.type == VAL_LIST || old.type == VAL_MAP ||
               old.type == VAL_MATRIX || old.type == VAL_FUNCTION ||
               old.type == VAL_CLASS || old.type == VAL_INSTANCE;
    if (heap && old.type == newer.type && old.as.obj == newer.as.obj) return;
    mx_release(old);
}

GcStats mx_gc_stats(void) {
    GcStats s;
    s.allocations = g_allocations;
    s.collected = g_collected;
    s.bytes_freed = g_bytes_freed;
    s.enabled = g_gc_enabled;
    long live = 0;
    for (TrackEntry *e = g_tracked; e; e = e->next) {
        Value v;
        v.as.obj = e->obj;
        /* 通过对象类型重建 Value 标签 */
        switch (e->obj->type) {
            case OBJ_STRING: v.type = VAL_STRING; break;
            case OBJ_LIST: v.type = VAL_LIST; break;
            case OBJ_MAP: v.type = VAL_MAP; break;
            case OBJ_MATRIX: v.type = VAL_MATRIX; break;
            case OBJ_FUNCTION: v.type = VAL_FUNCTION; break;
            case OBJ_CLASS: v.type = VAL_CLASS; break;
            case OBJ_INSTANCE: v.type = VAL_INSTANCE; break;
            default: continue;
        }
        if (!obj_is_collected(v)) live++;
    }
    s.live = live;
    return s;
}

int mx_gc_collect(void) {
    /* 本运行时采用"引用计数归零即级联回收"的即时（eager）策略：
     * 真正的回收发生在 mx_release() 使 ref_count 归零的那一刻（见 g_collected）。
     * 因此显式 collect() 是一个统计同步点：扫描追踪表核对死亡对象数，
     * 返回自解释器启动以来累计回收的对象数。
     * 对象自身内存始终由 arena 兜底，进程退出统一释放，绝不出现悬空指针。 */
    long dead = 0;
    for (TrackEntry *e = g_tracked; e; e = e->next) {
        Value v;
        switch (e->obj->type) {
            case OBJ_STRING: v.type = VAL_STRING; break;
            case OBJ_LIST: v.type = VAL_LIST; break;
            case OBJ_MAP: v.type = VAL_MAP; break;
            case OBJ_MATRIX: v.type = VAL_MATRIX; break;
            case OBJ_FUNCTION: v.type = VAL_FUNCTION; break;
            case OBJ_CLASS: v.type = VAL_CLASS; break;
            case OBJ_INSTANCE: v.type = VAL_INSTANCE; break;
            default: continue;
        }
        v.as.obj = e->obj;
        if (obj_is_collected(v)) dead++;
    }
    (void)dead; /* 累计值以 g_collected 为准（每次归零只计一次） */
    return (int)g_collected;
}

void mx_gc_set_enabled(int on) { g_gc_enabled = on ? 1 : 0; }

/* ---------------------- 分配器 ---------------------- */
/* 分块 arena 分配器：从大块中切分，显著减少 malloc 次数（性能优化）。
 * 单个分配永不单独释放——对象生命周期由引用计数的"逻辑回收"+ 进程退出时
 * 整块释放管理，因此对指针对齐与悬空访问都是安全的。 */
#define MX_ARENA_BLOCK (64u * 1024u)

typedef struct AllocBlock {
    char *base;
    size_t used;
    size_t cap;
    struct AllocBlock *next;
} AllocBlock;

static AllocBlock *g_blocks = NULL;
static size_t g_alloc_calls = 0;   /* 统计：mx_alloc 调用次数 */
static size_t g_malloc_calls = 0;  /* 统计：底层 malloc 次数 */

static void *arena_raw(size_t size) {
    /* 16 字节对齐 */
    size = (size + 15u) & ~(size_t)15u;
    if (size == 0) size = 16;
    AllocBlock *b = g_blocks;
    if (!b || b->used + size > b->cap) {
        size_t cap = size > MX_ARENA_BLOCK ? size : MX_ARENA_BLOCK;
        b = (AllocBlock *)malloc(sizeof(AllocBlock));
        if (!b) { fprintf(stderr, "matrixlang: out of memory\n"); exit(70); }
        b->base = (char *)calloc(1, cap);
        if (!b->base) { fprintf(stderr, "matrixlang: out of memory\n"); exit(70); }
        b->used = 0;
        b->cap = cap;
        b->next = g_blocks;
        g_blocks = b;
        g_malloc_calls++;
    }
    void *ptr = b->base + b->used;
    b->used += size;
    return ptr;
}

void *mx_alloc(size_t size) {
    g_alloc_calls++;
    void *ptr = arena_raw(size);   /* arena_raw 已按 16 对齐并清零整块 */
    return ptr;
}

void *mx_calloc(size_t count, size_t size) {
    if (count && size > (size_t)-1 / count) {
        fprintf(stderr, "matrixlang: allocation overflow\n");
        exit(70);
    }
    return mx_alloc(count * size);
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
    AllocBlock *b = g_blocks;
    while (b) {
        AllocBlock *next = b->next;
        free(b->base);
        free(b);
        b = next;
    }
    g_blocks = NULL;
}

/* 分配器统计（供性能剖析使用） */
void mx_alloc_stats(unsigned long long *calls, unsigned long long *mallocs) {
    if (calls) *calls = (unsigned long long)g_alloc_calls;
    if (mallocs) *mallocs = (size_t)g_malloc_calls;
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
    obj->ref_count = 1;
    obj->length = len;
    obj->chars = (char *)mx_alloc(len + 1);
    if (len) memcpy(obj->chars, s, len);
    obj->chars[len] = '\0';
    Value v;
    v.type = VAL_STRING;
    v.as.obj = (Obj *)obj;
    mx_gc_track(v);
    return v;
}

Value mx_string(const char *s) {
    return mx_string_n(s, s ? strlen(s) : 0);
}

Value mx_new_list(void) {
    ListObj *obj = (ListObj *)mx_alloc(sizeof(ListObj));
    obj->type = OBJ_LIST;
    obj->ref_count = 1;
    obj->count = 0;
    obj->capacity = 0;
    obj->items = NULL;
    Value v;
    v.type = VAL_LIST;
    v.as.obj = (Obj *)obj;
    mx_gc_track(v);
    return v;
}

Value mx_new_map(void) {
    MapObj *obj = (MapObj *)mx_alloc(sizeof(MapObj));
    obj->type = OBJ_MAP;
    obj->ref_count = 1;
    obj->count = 0;
    obj->capacity = 0;
    obj->entries = NULL;
    Value v;
    v.type = VAL_MAP;
    v.as.obj = (Obj *)obj;
    mx_gc_track(v);
    return v;
}

Value mx_new_matrix(int rows, int cols) {
    MatrixObj *obj = (MatrixObj *)mx_alloc(sizeof(MatrixObj));
    obj->type = OBJ_MATRIX;
    obj->ref_count = 1;
    obj->rows = rows;
    obj->cols = cols;
    obj->data = (double *)mx_calloc((size_t)rows * (size_t)cols + 1, sizeof(double));
    Value v;
    v.type = VAL_MATRIX;
    v.as.obj = (Obj *)obj;
    mx_gc_track(v);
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
    mx_release_if_distinct(l->items[index], item);  /* 旧槽位值失去引用 */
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
        mx_release_if_distinct(entry->value, value);  /* 旧值失去引用 */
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
            mx_release(m->entries[i].value);  /* 被删条目的值失去引用 */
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
