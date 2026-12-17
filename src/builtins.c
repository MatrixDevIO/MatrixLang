/* ============================================================
 * src/builtins.c —— 内建函数与内建类型方法
 * ============================================================ */
#include "mx.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

static int arg_error(Interp *in, int line, const char *fmt, ...) {
    va_list args;
    in->err.status = MX_ERR_RUNTIME;
    in->err.line = line;
    va_start(args, fmt);
    vsnprintf(in->err.message, sizeof(in->err.message), fmt, args);
    va_end(args);
    return MX_ERR_RUNTIME;
}

static const char *str_of(Value v) {
    return v.type == VAL_STRING ? ((StringObj *)v.as.obj)->chars : NULL;
}

static void write_text(Interp *in, const char *text) {
    fputs(text, in->out);
}

/* ---------------------- 基础内建 ---------------------- */

static int bf_print(Interp *in, int argc, Value *args, Value self, Value *out) {
    StrBuf sb;
    sb_init(&sb);
    for (int i = 0; i < argc; i++) {
        if (i) sb_putc(&sb, ' ');
        if (args[i].type == VAL_STRING) {
            StringObj *s = (StringObj *)args[i].as.obj;
            sb_puts(&sb, s->chars);
        } else {
            mx_to_string(args[i], &sb);
        }
    }
    sb_putc(&sb, '\n');
    write_text(in, sb.data);
    *out = mx_nil();
    return MX_OK;
}

static int bf_len(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1) return arg_error(in, 0, "len() expects 1 argument");
    Value v = args[0];
    switch (v.type) {
        case VAL_LIST: *out = mx_number(((ListObj *)v.as.obj)->count); return MX_OK;
        case VAL_STRING: *out = mx_number((double)((StringObj *)v.as.obj)->length); return MX_OK;
        case VAL_MAP: *out = mx_number((double)((MapObj *)v.as.obj)->count); return MX_OK;
        case VAL_MATRIX: {
            MatrixObj *m = (MatrixObj *)v.as.obj;
            *out = mx_number((double)(m->rows * m->cols));
            return MX_OK;
        }
        default:
            return arg_error(in, 0, "len() expects a list, string, map or matrix, got %s",
                             mx_type_name(v));
    }
}

static int bf_type_of(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1) return arg_error(in, 0, "type_of() expects 1 argument");
    *out = mx_string(mx_type_name(args[0]));
    return MX_OK;
}

static int bf_str(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1) return arg_error(in, 0, "str() expects 1 argument");
    if (args[0].type == VAL_STRING) {
        *out = args[0];
        return MX_OK;
    }
    StrBuf sb;
    sb_init(&sb);
    mx_to_string(args[0], &sb);
    *out = mx_string_n(sb.data, sb.len);
    return MX_OK;
}

static int bf_repr(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1) return arg_error(in, 0, "repr() expects 1 argument");
    StrBuf sb;
    sb_init(&sb);
    mx_repr(args[0], &sb);
    *out = mx_string_n(sb.data, sb.len);
    return MX_OK;
}

static int bf_num(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1) return arg_error(in, 0, "num() expects 1 argument");
    Value v = args[0];
    if (v.type == VAL_NUMBER) {
        *out = v;
        return MX_OK;
    }
    if (v.type == VAL_BOOL) {
        *out = mx_number(v.as.boolean ? 1 : 0);
        return MX_OK;
    }
    if (v.type == VAL_STRING) {
        char *end = NULL;
        double d = strtod(((StringObj *)v.as.obj)->chars, &end);
        if (end && *end == '\0' && end != ((StringObj *)v.as.obj)->chars) {
            *out = mx_number(d);
            return MX_OK;
        }
        return arg_error(in, 0, "num() cannot convert \"%s\" to a number", str_of(v));
    }
    return arg_error(in, 0, "num() cannot convert %s to a number", mx_type_name(v));
}

static int bf_int(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1) return arg_error(in, 0, "int() expects 1 argument");
    Value v = args[0];
    if (v.type == VAL_NUMBER) {
        *out = mx_number(trunc(v.as.number));
        return MX_OK;
    }
    if (v.type == VAL_STRING) {
        double d = strtod(((StringObj *)v.as.obj)->chars, NULL);
        *out = mx_number(trunc(d));
        return MX_OK;
    }
    return arg_error(in, 0, "int() expects a number or string");
}

static int bf_float(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1) return arg_error(in, 0, "float() expects 1 argument");
    Value v = args[0];
    if (v.type == VAL_NUMBER) {
        *out = v;
        return MX_OK;
    }
    if (v.type == VAL_STRING) {
        *out = mx_number(strtod(((StringObj *)v.as.obj)->chars, NULL));
        return MX_OK;
    }
    return arg_error(in, 0, "float() expects a number or string");
}

static int bf_bool(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1) return arg_error(in, 0, "bool() expects 1 argument");
    *out = mx_bool(mx_truthy(args[0]));
    return MX_OK;
}

static int bf_input(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc > 0 && args[0].type == VAL_STRING) {
        write_text(in, str_of(args[0]));
        fflush(in->out);
    }
    StrBuf sb;
    sb_init(&sb);
    int c;
    int seen = 0;
    while ((c = fgetc(in->in)) != EOF) {
        seen = 1;
        if (c == '\n') break;
        sb_putc(&sb, (char)c);
    }
    if (!seen && sb.len == 0) {
        *out = mx_nil();
        return MX_OK;
    }
    *out = mx_string_n(sb.data, sb.len);
    return MX_OK;
}

static int bf_assert(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1) return arg_error(in, 0, "assert() expects at least 1 argument");
    if (!mx_truthy(args[0])) {
        const char *message = "Assertion failed";
        if (argc > 1) {
            StrBuf sb;
            sb_init(&sb);
            mx_to_string(args[1], &sb);
            message = sb.data;
        }
        return arg_error(in, 0, "%s", message);
    }
    *out = mx_nil();
    return MX_OK;
}

static int bf_error(Interp *in, int argc, Value *args, Value self, Value *out) {
    StrBuf sb;
    sb_init(&sb);
    if (argc > 0) mx_to_string(args[0], &sb);
    else sb_puts(&sb, "error");
    in->err.status = MX_ERR_THROW;
    in->err.value = mx_error_value(sb.data, "Error", 0);
    snprintf(in->err.message, sizeof(in->err.message), "%s", sb.data);
    return MX_ERR_THROW;
}

static int bf_range(Interp *in, int argc, Value *args, Value self, Value *out) {
    double start = 0.0;
    double end = 0.0;
    double step = 1.0;
    if (argc == 1) {
        if (args[0].type != VAL_NUMBER) return arg_error(in, 0, "range() expects numbers");
        end = args[0].as.number;
    } else if (argc >= 2) {
        if (args[0].type != VAL_NUMBER || args[1].type != VAL_NUMBER) {
            return arg_error(in, 0, "range() expects numbers");
        }
        start = args[0].as.number;
        end = args[1].as.number;
        if (argc >= 3) {
            if (args[2].type != VAL_NUMBER) return arg_error(in, 0, "range() expects numbers");
            step = args[2].as.number;
        }
    } else {
        return arg_error(in, 0, "range() expects 1 to 3 arguments");
    }
    if (step == 0.0) return arg_error(in, 0, "range() step cannot be zero");
    Value list = mx_new_list();
    if (step > 0) {
        for (double v = start; v < end; v += step) mx_list_push(list, mx_number(v));
    } else {
        for (double v = start; v > end; v += step) mx_list_push(list, mx_number(v));
    }
    *out = list;
    return MX_OK;
}

static int list_numbers(Interp *in, Value list, int line) {
    if (list.type != VAL_LIST) return arg_error(in, line, "Expected a list of numbers");
    ListObj *l = (ListObj *)list.as.obj;
    for (int i = 0; i < l->count; i++) {
        if (l->items[i].type != VAL_NUMBER) {
            return arg_error(in, line, "Expected a list of numbers");
        }
    }
    return MX_OK;
}

static int bf_sum(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1) return arg_error(in, 0, "sum() expects 1 argument");
    int st = list_numbers(in, args[0], 0);
    if (st != MX_OK) return st;
    ListObj *l = (ListObj *)args[0].as.obj;
    double total = 0.0;
    for (int i = 0; i < l->count; i++) total += l->items[i].as.number;
    *out = mx_number(total);
    return MX_OK;
}

static int bf_min(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc == 1 && args[0].type == VAL_LIST) {
        int st = list_numbers(in, args[0], 0);
        if (st != MX_OK) return st;
        ListObj *l = (ListObj *)args[0].as.obj;
        if (l->count == 0) return arg_error(in, 0, "min() of an empty list");
        double best = l->items[0].as.number;
        for (int i = 1; i < l->count; i++) {
            if (l->items[i].as.number < best) best = l->items[i].as.number;
        }
        *out = mx_number(best);
        return MX_OK;
    }
    if (argc < 1) return arg_error(in, 0, "min() expects at least 1 argument");
    double best = 0.0;
    for (int i = 0; i < argc; i++) {
        if (args[i].type != VAL_NUMBER) return arg_error(in, 0, "min() expects numbers");
        if (i == 0 || args[i].as.number < best) best = args[i].as.number;
    }
    *out = mx_number(best);
    return MX_OK;
}

static int bf_max(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc == 1 && args[0].type == VAL_LIST) {
        int st = list_numbers(in, args[0], 0);
        if (st != MX_OK) return st;
        ListObj *l = (ListObj *)args[0].as.obj;
        if (l->count == 0) return arg_error(in, 0, "max() of an empty list");
        double best = l->items[0].as.number;
        for (int i = 1; i < l->count; i++) {
            if (l->items[i].as.number > best) best = l->items[i].as.number;
        }
        *out = mx_number(best);
        return MX_OK;
    }
    if (argc < 1) return arg_error(in, 0, "max() expects at least 1 argument");
    double best = 0.0;
    for (int i = 0; i < argc; i++) {
        if (args[i].type != VAL_NUMBER) return arg_error(in, 0, "max() expects numbers");
        if (i == 0 || args[i].as.number > best) best = args[i].as.number;
    }
    *out = mx_number(best);
    return MX_OK;
}

static int bf_abs(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1 || args[0].type != VAL_NUMBER) return arg_error(in, 0, "abs() expects a number");
    *out = mx_number(fabs(args[0].as.number));
    return MX_OK;
}

static int math1(Interp *in, int argc, Value *args, Value self, Value *out, double (*fn)(double),
                 const char *name) {
    if (argc < 1 || args[0].type != VAL_NUMBER) {
        return arg_error(in, 0, "%s() expects a number", name);
    }
    *out = mx_number(fn(args[0].as.number));
    return MX_OK;
}

static int bf_floor(Interp *in, int argc, Value *args, Value self, Value *out) {
    return math1(in, argc, args, self, out, floor, "floor");
}
static int bf_ceil(Interp *in, int argc, Value *args, Value self, Value *out) {
    return math1(in, argc, args, self, out, ceil, "ceil");
}
static int bf_round(Interp *in, int argc, Value *args, Value self, Value *out) {
    return math1(in, argc, args, self, out, round, "round");
}
static int bf_sqrt(Interp *in, int argc, Value *args, Value self, Value *out) {
    return math1(in, argc, args, self, out, sqrt, "sqrt");
}
static int bf_sin(Interp *in, int argc, Value *args, Value self, Value *out) {
    return math1(in, argc, args, self, out, sin, "sin");
}
static int bf_cos(Interp *in, int argc, Value *args, Value self, Value *out) {
    return math1(in, argc, args, self, out, cos, "cos");
}
static int bf_tan(Interp *in, int argc, Value *args, Value self, Value *out) {
    return math1(in, argc, args, self, out, tan, "tan");
}
static int bf_ln(Interp *in, int argc, Value *args, Value self, Value *out) {
    return math1(in, argc, args, self, out, log, "ln");
}
static int bf_log10(Interp *in, int argc, Value *args, Value self, Value *out) {
    return math1(in, argc, args, self, out, log10, "log10");
}
static int bf_exp(Interp *in, int argc, Value *args, Value self, Value *out) {
    return math1(in, argc, args, self, out, exp, "exp");
}

static int bf_pow(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 2 || args[0].type != VAL_NUMBER || args[1].type != VAL_NUMBER) {
        return arg_error(in, 0, "pow() expects 2 numbers");
    }
    *out = mx_number(pow(args[0].as.number, args[1].as.number));
    return MX_OK;
}

static int bf_matrix(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1 || args[0].type != VAL_LIST) return arg_error(in, 0, "matrix() expects a list of rows");
    ListObj *rows = (ListObj *)args[0].as.obj;
    if (rows->count == 0) return arg_error(in, 0, "matrix() needs at least one row");
    int cols = -1;
    for (int i = 0; i < rows->count; i++) {
        if (rows->items[i].type != VAL_LIST) {
            return arg_error(in, 0, "matrix() expects a list of lists");
        }
        int count = ((ListObj *)rows->items[i].as.obj)->count;
        if (cols == -1) cols = count;
        else if (cols != count) {
            return arg_error(in, 0, "matrix() rows must all have the same length");
        }
        for (int k = 0; k < count; k++) {
            if (((ListObj *)rows->items[i].as.obj)->items[k].type != VAL_NUMBER) {
                return arg_error(in, 0, "matrix() expects numbers");
            }
        }
    }
    Value matrix = mx_new_matrix(rows->count, cols);
    for (int r = 0; r < rows->count; r++) {
        ListObj *row = (ListObj *)rows->items[r].as.obj;
        for (int c = 0; c < cols; c++) {
            mx_matrix_set(matrix, r, c, row->items[c].as.number);
        }
    }
    *out = matrix;
    return MX_OK;
}

static int bf_keys(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1 || args[0].type != VAL_MAP) return arg_error(in, 0, "keys() expects a map");
    MapObj *m = (MapObj *)args[0].as.obj;
    Value list = mx_new_list();
    for (int i = 0; i < m->count; i++) mx_list_push(list, mx_string(m->entries[i].key));
    *out = list;
    return MX_OK;
}

static int bf_values(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1 || args[0].type != VAL_MAP) return arg_error(in, 0, "values() expects a map");
    MapObj *m = (MapObj *)args[0].as.obj;
    Value list = mx_new_list();
    for (int i = 0; i < m->count; i++) mx_list_push(list, m->entries[i].value);
    *out = list;
    return MX_OK;
}

static int compare_values(Value a, Value b) {
    if (a.type == VAL_NUMBER && b.type == VAL_NUMBER) {
        if (a.as.number < b.as.number) return -1;
        if (a.as.number > b.as.number) return 1;
        return 0;
    }
    if (a.type == VAL_STRING && b.type == VAL_STRING) {
        return strcmp(str_of(a), str_of(b));
    }
    return 0;
}

static int bf_sort(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1 || args[0].type != VAL_LIST) return arg_error(in, 0, "sort() expects a list");
    ListObj *l = (ListObj *)args[0].as.obj;
    Value sorted = mx_new_list();
    for (int i = 0; i < l->count; i++) mx_list_push(sorted, l->items[i]);
    ListObj *s = (ListObj *)sorted.as.obj;
    for (int i = 1; i < s->count; i++) {
        Value key = s->items[i];
        int j = i - 1;
        while (j >= 0 && compare_values(s->items[j], key) > 0) {
            s->items[j + 1] = s->items[j];
            j--;
        }
        s->items[j + 1] = key;
    }
    *out = sorted;
    return MX_OK;
}

static int bf_sort_by(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 2 || args[0].type != VAL_LIST || args[1].type != VAL_FUNCTION) {
        return arg_error(in, 0, "sort_by() expects a list and a function");
    }
    ListObj *l = (ListObj *)args[0].as.obj;
    Value sorted = mx_new_list();
    for (int i = 0; i < l->count; i++) mx_list_push(sorted, l->items[i]);
    ListObj *s = (ListObj *)sorted.as.obj;
    for (int i = 1; i < s->count; i++) {
        Value key = s->items[i];
        Value key_value;
        int st = mx_call_value(in, args[1], 1, &key, mx_nil(), &key_value);
        if (st != MX_OK) return st;
        int j = i - 1;
        while (j >= 0) {
            Value other_key;
            st = mx_call_value(in, args[1], 1, &s->items[j], mx_nil(), &other_key);
            if (st != MX_OK) return st;
            double a = key_value.type == VAL_NUMBER ? key_value.as.number : 0.0;
            double b = other_key.type == VAL_NUMBER ? other_key.as.number : 0.0;
            if (a >= b) break;
            s->items[j + 1] = s->items[j];
            j--;
        }
        s->items[j + 1] = key;
    }
    *out = sorted;
    return MX_OK;
}

static int bf_map(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 2 || args[0].type != VAL_LIST || args[1].type != VAL_FUNCTION) {
        return arg_error(in, 0, "map() expects a list and a function");
    }
    ListObj *l = (ListObj *)args[0].as.obj;
    Value result = mx_new_list();
    for (int i = 0; i < l->count; i++) {
        Value item = l->items[i];
        Value mapped;
        int st = mx_call_value(in, args[1], 1, &item, mx_nil(), &mapped);
        if (st != MX_OK) return st;
        mx_list_push(result, mapped);
    }
    *out = result;
    return MX_OK;
}

static int bf_filter(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 2 || args[0].type != VAL_LIST || args[1].type != VAL_FUNCTION) {
        return arg_error(in, 0, "filter() expects a list and a function");
    }
    ListObj *l = (ListObj *)args[0].as.obj;
    Value result = mx_new_list();
    for (int i = 0; i < l->count; i++) {
        Value item = l->items[i];
        Value keep;
        int st = mx_call_value(in, args[1], 1, &item, mx_nil(), &keep);
        if (st != MX_OK) return st;
        if (mx_truthy(keep)) mx_list_push(result, item);
    }
    *out = result;
    return MX_OK;
}

static int bf_fold(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 3 || args[0].type != VAL_LIST || args[2].type != VAL_FUNCTION) {
        return arg_error(in, 0, "fold() expects a list, an initial value and a function");
    }
    ListObj *l = (ListObj *)args[0].as.obj;
    Value acc = args[1];
    for (int i = 0; i < l->count; i++) {
        Value pair[2];
        pair[0] = acc;
        pair[1] = l->items[i];
        Value next;
        int st = mx_call_value(in, args[2], 2, pair, mx_nil(), &next);
        if (st != MX_OK) return st;
        acc = next;
    }
    *out = acc;
    return MX_OK;
}

static int bf_reduce(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 2 || args[0].type != VAL_LIST || args[1].type != VAL_FUNCTION) {
        return arg_error(in, 0, "reduce() expects a list and a function");
    }
    ListObj *l = (ListObj *)args[0].as.obj;
    if (l->count == 0) return arg_error(in, 0, "reduce() of an empty list");
    Value acc = l->items[0];
    for (int i = 1; i < l->count; i++) {
        Value pair[2];
        pair[0] = acc;
        pair[1] = l->items[i];
        Value next;
        int st = mx_call_value(in, args[1], 2, pair, mx_nil(), &next);
        if (st != MX_OK) return st;
        acc = next;
    }
    *out = acc;
    return MX_OK;
}

static int bf_join(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1 || args[0].type != VAL_LIST) return arg_error(in, 0, "join() expects a list");
    const char *sep = "";
    if (argc > 1 && args[1].type == VAL_STRING) sep = str_of(args[1]);
    ListObj *l = (ListObj *)args[0].as.obj;
    StrBuf sb;
    sb_init(&sb);
    for (int i = 0; i < l->count; i++) {
        if (i) sb_puts(&sb, sep);
        if (l->items[i].type == VAL_STRING) {
            sb_puts(&sb, str_of(l->items[i]));
        } else {
            mx_to_string(l->items[i], &sb);
        }
    }
    *out = mx_string_n(sb.data, sb.len);
    return MX_OK;
}

static int bf_split(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1 || args[0].type != VAL_STRING) return arg_error(in, 0, "split() expects a string");
    const char *sep = " ";
    if (argc > 1 && args[1].type == VAL_STRING) sep = str_of(args[1]);
    const char *text = str_of(args[0]);
    size_t sep_len = strlen(sep);
    Value list = mx_new_list();
    if (sep_len == 0) {
        mx_list_push(list, mx_string(text));
        *out = list;
        return MX_OK;
    }
    const char *cursor = text;
    for (;;) {
        const char *hit = strstr(cursor, sep);
        if (!hit) {
            mx_list_push(list, mx_string(cursor));
            break;
        }
        mx_list_push(list, mx_string_n(cursor, (size_t)(hit - cursor)));
        cursor = hit + sep_len;
    }
    *out = list;
    return MX_OK;
}

static int bf_replace(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 3) return arg_error(in, 0, "replace() expects 3 arguments");
    if (args[0].type != VAL_STRING || args[1].type != VAL_STRING || args[2].type != VAL_STRING) {
        return arg_error(in, 0, "replace() expects strings");
    }
    const char *text = str_of(args[0]);
    const char *from = str_of(args[1]);
    const char *to = str_of(args[2]);
    size_t from_len = strlen(from);
    StrBuf sb;
    sb_init(&sb);
    if (from_len == 0) {
        sb_puts(&sb, text);
    } else {
        const char *cursor = text;
        for (;;) {
            const char *hit = strstr(cursor, from);
            if (!hit) {
                sb_puts(&sb, cursor);
                break;
            }
            size_t prefix = (size_t)(hit - cursor);
            char *chunk = mx_strndup(cursor, prefix);
            sb_puts(&sb, chunk);
            sb_puts(&sb, to);
            cursor = hit + from_len;
        }
    }
    *out = mx_string_n(sb.data, sb.len);
    return MX_OK;
}

static int bf_upper(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1 || args[0].type != VAL_STRING) return arg_error(in, 0, "upper() expects a string");
    const char *text = str_of(args[0]);
    size_t n = strlen(text);
    char *buf = (char *)mx_alloc(n + 1);
    for (size_t i = 0; i < n; i++) {
        buf[i] = (char)toupper((unsigned char)text[i]);
    }
    buf[n] = '\0';
    *out = mx_string_n(buf, n);
    return MX_OK;
}

static int bf_lower(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1 || args[0].type != VAL_STRING) return arg_error(in, 0, "lower() expects a string");
    const char *text = str_of(args[0]);
    size_t n = strlen(text);
    char *buf = (char *)mx_alloc(n + 1);
    for (size_t i = 0; i < n; i++) {
        buf[i] = (char)tolower((unsigned char)text[i]);
    }
    buf[n] = '\0';
    *out = mx_string_n(buf, n);
    return MX_OK;
}

static int bf_trim(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1 || args[0].type != VAL_STRING) return arg_error(in, 0, "trim() expects a string");
    const char *text = str_of(args[0]);
    size_t n = strlen(text);
    size_t start = 0;
    while (start < n && isspace((unsigned char)text[start])) start++;
    size_t end = n;
    while (end > start && isspace((unsigned char)text[end - 1])) end--;
    *out = mx_string_n(text + start, end - start);
    return MX_OK;
}

static int bf_starts_with(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 2 || args[0].type != VAL_STRING || args[1].type != VAL_STRING) {
        return arg_error(in, 0, "starts_with() expects 2 strings");
    }
    const char *text = str_of(args[0]);
    const char *prefix = str_of(args[1]);
    *out = mx_bool(strncmp(text, prefix, strlen(prefix)) == 0);
    return MX_OK;
}

static int bf_ends_with(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 2 || args[0].type != VAL_STRING || args[1].type != VAL_STRING) {
        return arg_error(in, 0, "ends_with() expects 2 strings");
    }
    const char *text = str_of(args[0]);
    const char *suffix = str_of(args[1]);
    size_t tl = strlen(text);
    size_t sl = strlen(suffix);
    *out = mx_bool(tl >= sl && strcmp(text + tl - sl, suffix) == 0);
    return MX_OK;
}

static int bf_contains(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 2) return arg_error(in, 0, "contains() expects 2 arguments");
    if (args[0].type == VAL_STRING && args[1].type == VAL_STRING) {
        *out = mx_bool(strstr(str_of(args[0]), str_of(args[1])) != NULL);
        return MX_OK;
    }
    if (args[0].type == VAL_LIST) {
        ListObj *l = (ListObj *)args[0].as.obj;
        int found = 0;
        for (int i = 0; i < l->count; i++) {
            if (mx_equals(l->items[i], args[1])) {
                found = 1;
                break;
            }
        }
        *out = mx_bool(found);
        return MX_OK;
    }
    if (args[0].type == VAL_MAP) {
        *out = mx_bool(mx_map_has(args[0], str_of(args[1])));
        return MX_OK;
    }
    return arg_error(in, 0, "contains() expects a string or list");
}

static int bf_index_of(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 2) return arg_error(in, 0, "index_of() expects 2 arguments");
    if (args[0].type == VAL_STRING && args[1].type == VAL_STRING) {
        const char *hit = strstr(str_of(args[0]), str_of(args[1]));
        *out = mx_number(hit ? (double)(hit - str_of(args[0])) : -1.0);
        return MX_OK;
    }
    if (args[0].type == VAL_LIST) {
        ListObj *l = (ListObj *)args[0].as.obj;
        for (int i = 0; i < l->count; i++) {
            if (mx_equals(l->items[i], args[1])) {
                *out = mx_number((double)i);
                return MX_OK;
            }
        }
        *out = mx_number(-1.0);
        return MX_OK;
    }
    return arg_error(in, 0, "index_of() expects a string or list");
}

static int bf_read_file(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1 || args[0].type != VAL_STRING) return arg_error(in, 0, "read_file() expects a path");
    FILE *f = fopen(str_of(args[0]), "rb");
    if (!f) return arg_error(in, 0, "Cannot open file: %s", str_of(args[0]));
    StrBuf sb;
    sb_init(&sb);
    int c;
    while ((c = fgetc(f)) != EOF) sb_putc(&sb, (char)c);
    fclose(f);
    *out = mx_string_n(sb.data, sb.len);
    return MX_OK;
}

static int bf_write_file(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 2 || args[0].type != VAL_STRING || args[1].type != VAL_STRING) {
        return arg_error(in, 0, "write_file() expects a path and content");
    }
    FILE *f = fopen(str_of(args[0]), "wb");
    if (!f) return arg_error(in, 0, "Cannot write file: %s", str_of(args[0]));
    fputs(str_of(args[1]), f);
    fclose(f);
    *out = mx_bool(1);
    return MX_OK;
}

/* ---------------------- 内建类型方法 ---------------------- */

typedef struct {
    const char *name;
    NativeFn fn;
} MethodEntry;

static int m_list_map(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1 || args[0].type != VAL_FUNCTION) return arg_error(in, 0, "map() expects a function");
    ListObj *l = (ListObj *)self.as.obj;
    Value result = mx_new_list();
    for (int i = 0; i < l->count; i++) {
        Value item = l->items[i];
        Value mapped;
        int st = mx_call_value(in, args[0], 1, &item, mx_nil(), &mapped);
        if (st != MX_OK) return st;
        mx_list_push(result, mapped);
    }
    *out = result;
    return MX_OK;
}

static int m_list_filter(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1 || args[0].type != VAL_FUNCTION) {
        return arg_error(in, 0, "filter() expects a function");
    }
    ListObj *l = (ListObj *)self.as.obj;
    Value result = mx_new_list();
    for (int i = 0; i < l->count; i++) {
        Value item = l->items[i];
        Value keep;
        int st = mx_call_value(in, args[0], 1, &item, mx_nil(), &keep);
        if (st != MX_OK) return st;
        if (mx_truthy(keep)) mx_list_push(result, item);
    }
    *out = result;
    return MX_OK;
}

static int m_list_fold(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 2 || args[1].type != VAL_FUNCTION) {
        return arg_error(in, 0, "fold() expects an initial value and a function");
    }
    ListObj *l = (ListObj *)self.as.obj;
    Value acc = args[0];
    for (int i = 0; i < l->count; i++) {
        Value pair[2];
        pair[0] = acc;
        pair[1] = l->items[i];
        Value next;
        int st = mx_call_value(in, args[1], 2, pair, mx_nil(), &next);
        if (st != MX_OK) return st;
        acc = next;
    }
    *out = acc;
    return MX_OK;
}

static int m_list_push(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1) return arg_error(in, 0, "push() expects a value");
    mx_list_push(self, args[0]);
    *out = self;
    return MX_OK;
}

static int m_list_pop(Interp *in, int argc, Value *args, Value self, Value *out) {
    ListObj *l = (ListObj *)self.as.obj;
    if (l->count == 0) return arg_error(in, 0, "pop() on an empty list");
    *out = l->items[l->count - 1];
    l->count--;
    return MX_OK;
}

static int m_list_join(Interp *in, int argc, Value *args, Value self, Value *out) {
    const char *sep = "";
    if (argc > 0 && args[0].type == VAL_STRING) sep = str_of(args[0]);
    ListObj *l = (ListObj *)self.as.obj;
    StrBuf sb;
    sb_init(&sb);
    for (int i = 0; i < l->count; i++) {
        if (i) sb_puts(&sb, sep);
        if (l->items[i].type == VAL_STRING) sb_puts(&sb, str_of(l->items[i]));
        else mx_to_string(l->items[i], &sb);
    }
    *out = mx_string_n(sb.data, sb.len);
    return MX_OK;
}

static int m_list_reverse(Interp *in, int argc, Value *args, Value self, Value *out) {
    ListObj *l = (ListObj *)self.as.obj;
    Value result = mx_new_list();
    for (int i = l->count - 1; i >= 0; i--) mx_list_push(result, l->items[i]);
    *out = result;
    return MX_OK;
}

static int m_list_slice(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1 || args[0].type != VAL_NUMBER ||
        (argc > 1 && args[1].type != VAL_NUMBER)) {
        return arg_error(in, 0, "slice() expects numbers");
    }
    ListObj *l = (ListObj *)self.as.obj;
    int start = (int)args[0].as.number;
    int end = argc > 1 ? (int)args[1].as.number : l->count;
    if (start < 0) start += l->count;
    if (end < 0) end += l->count;
    if (start < 0) start = 0;
    if (end > l->count) end = l->count;
    Value result = mx_new_list();
    for (int i = start; i < end; i++) mx_list_push(result, l->items[i]);
    *out = result;
    return MX_OK;
}

static int m_list_len(Interp *in, int argc, Value *args, Value self, Value *out) {
    *out = mx_number((double)((ListObj *)self.as.obj)->count);
    return MX_OK;
}

static int m_list_is_empty(Interp *in, int argc, Value *args, Value self, Value *out) {
    *out = mx_bool(((ListObj *)self.as.obj)->count == 0);
    return MX_OK;
}

static int m_list_first(Interp *in, int argc, Value *args, Value self, Value *out) {
    ListObj *l = (ListObj *)self.as.obj;
    if (l->count == 0) return arg_error(in, 0, "first() on an empty list");
    *out = l->items[0];
    return MX_OK;
}

static int m_list_last(Interp *in, int argc, Value *args, Value self, Value *out) {
    ListObj *l = (ListObj *)self.as.obj;
    if (l->count == 0) return arg_error(in, 0, "last() on an empty list");
    *out = l->items[l->count - 1];
    return MX_OK;
}

static int m_list_sum(Interp *in, int argc, Value *args, Value self, Value *out) {
    ListObj *l = (ListObj *)self.as.obj;
    double total = 0.0;
    for (int i = 0; i < l->count; i++) {
        if (l->items[i].type != VAL_NUMBER) return arg_error(in, 0, "sum() expects numbers");
        total += l->items[i].as.number;
    }
    *out = mx_number(total);
    return MX_OK;
}

static int m_list_contains(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1) return arg_error(in, 0, "contains() expects a value");
    ListObj *l = (ListObj *)self.as.obj;
    int found = 0;
    for (int i = 0; i < l->count; i++) {
        if (mx_equals(l->items[i], args[0])) {
            found = 1;
            break;
        }
    }
    *out = mx_bool(found);
    return MX_OK;
}

static int m_list_remove(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1) return arg_error(in, 0, "remove() expects a value");
    ListObj *l = (ListObj *)self.as.obj;
    for (int i = 0; i < l->count; i++) {
        if (mx_equals(l->items[i], args[0])) {
            for (int j = i; j < l->count - 1; j++) l->items[j] = l->items[j + 1];
            l->count--;
            break;
        }
    }
    *out = self;
    return MX_OK;
}

static int m_map_get(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1 || args[0].type != VAL_STRING) return arg_error(in, 0, "get() expects a key");
    *out = mx_map_get(self, str_of(args[0]));
    return MX_OK;
}

static int m_map_set(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 2 || args[0].type != VAL_STRING) {
        return arg_error(in, 0, "set() expects a key and a value");
    }
    mx_map_set(self, str_of(args[0]), args[1]);
    *out = self;
    return MX_OK;
}

static int m_map_has(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1 || args[0].type != VAL_STRING) return arg_error(in, 0, "has() expects a key");
    *out = mx_bool(mx_map_has(self, str_of(args[0])));
    return MX_OK;
}

static int m_map_remove(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1 || args[0].type != VAL_STRING) return arg_error(in, 0, "remove() expects a key");
    mx_map_remove(self, str_of(args[0]));
    *out = self;
    return MX_OK;
}

static int m_map_keys(Interp *in, int argc, Value *args, Value self, Value *out) {
    MapObj *m = (MapObj *)self.as.obj;
    Value list = mx_new_list();
    for (int i = 0; i < m->count; i++) mx_list_push(list, mx_string(m->entries[i].key));
    *out = list;
    return MX_OK;
}

static int m_map_values(Interp *in, int argc, Value *args, Value self, Value *out) {
    MapObj *m = (MapObj *)self.as.obj;
    Value list = mx_new_list();
    for (int i = 0; i < m->count; i++) mx_list_push(list, m->entries[i].value);
    *out = list;
    return MX_OK;
}

static int m_map_len(Interp *in, int argc, Value *args, Value self, Value *out) {
    *out = mx_number((double)((MapObj *)self.as.obj)->count);
    return MX_OK;
}

static int m_map_merge(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1 || args[0].type != VAL_MAP) return arg_error(in, 0, "merge() expects a map");
    Value result = mx_new_map();
    MapObj *a = (MapObj *)self.as.obj;
    MapObj *b = (MapObj *)args[0].as.obj;
    for (int i = 0; i < a->count; i++) mx_map_set(result, a->entries[i].key, a->entries[i].value);
    for (int i = 0; i < b->count; i++) mx_map_set(result, b->entries[i].key, b->entries[i].value);
    *out = result;
    return MX_OK;
}

static int m_string_upper(Interp *in, int argc, Value *args, Value self, Value *out) {
    return bf_upper(in, 1, (Value[]){self}, self, out);
}

static int m_string_lower(Interp *in, int argc, Value *args, Value self, Value *out) {
    return bf_lower(in, 1, (Value[]){self}, self, out);
}

static int m_string_trim(Interp *in, int argc, Value *args, Value self, Value *out) {
    return bf_trim(in, 1, (Value[]){self}, self, out);
}

static int m_string_split(Interp *in, int argc, Value *args, Value self, Value *out) {
    Value call_args[2];
    call_args[0] = self;
    call_args[1] = argc > 0 ? args[0] : mx_string(" ");
    return bf_split(in, 2, call_args, self, out);
}

static int m_string_replace(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 2) return arg_error(in, 0, "replace() expects 2 arguments");
    Value call_args[3];
    call_args[0] = self;
    call_args[1] = args[0];
    call_args[2] = args[1];
    return bf_replace(in, 3, call_args, self, out);
}

static int m_string_starts_with(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1) return arg_error(in, 0, "starts_with() expects a string");
    Value call_args[2];
    call_args[0] = self;
    call_args[1] = args[0];
    return bf_starts_with(in, 2, call_args, self, out);
}

static int m_string_ends_with(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1) return arg_error(in, 0, "ends_with() expects a string");
    Value call_args[2];
    call_args[0] = self;
    call_args[1] = args[0];
    return bf_ends_with(in, 2, call_args, self, out);
}

static int m_string_contains(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1) return arg_error(in, 0, "contains() expects a string");
    Value call_args[2];
    call_args[0] = self;
    call_args[1] = args[0];
    return bf_contains(in, 2, call_args, self, out);
}

static int m_string_index_of(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1) return arg_error(in, 0, "index_of() expects a string");
    Value call_args[2];
    call_args[0] = self;
    call_args[1] = args[0];
    return bf_index_of(in, 2, call_args, self, out);
}

static int m_string_chars(Interp *in, int argc, Value *args, Value self, Value *out) {
    StringObj *s = (StringObj *)self.as.obj;
    Value list = mx_new_list();
    for (size_t i = 0; i < s->length; i++) mx_list_push(list, mx_string_n(s->chars + i, 1));
    *out = list;
    return MX_OK;
}

static int m_string_repeat(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1 || args[0].type != VAL_NUMBER) return arg_error(in, 0, "repeat() expects a number");
    int times = (int)args[0].as.number;
    StringObj *s = (StringObj *)self.as.obj;
    StrBuf sb;
    sb_init(&sb);
    for (int i = 0; i < times; i++) sb_puts(&sb, s->chars);
    *out = mx_string_n(sb.data, sb.len);
    return MX_OK;
}

static int m_string_reverse(Interp *in, int argc, Value *args, Value self, Value *out) {
    StringObj *s = (StringObj *)self.as.obj;
    StrBuf sb;
    sb_init(&sb);
    for (size_t i = s->length; i > 0; i--) sb_putc(&sb, s->chars[i - 1]);
    *out = mx_string_n(sb.data, sb.len);
    return MX_OK;
}

static int m_string_len(Interp *in, int argc, Value *args, Value self, Value *out) {
    *out = mx_number((double)((StringObj *)self.as.obj)->length);
    return MX_OK;
}

static int m_matrix_transpose(Interp *in, int argc, Value *args, Value self, Value *out) {
    *out = mx_matrix_transpose(self);
    return MX_OK;
}

static int m_matrix_shape(Interp *in, int argc, Value *args, Value self, Value *out) {
    MatrixObj *m = (MatrixObj *)self.as.obj;
    Value list = mx_new_list();
    mx_list_push(list, mx_number((double)m->rows));
    mx_list_push(list, mx_number((double)m->cols));
    *out = list;
    return MX_OK;
}

static int m_matrix_to_list(Interp *in, int argc, Value *args, Value self, Value *out) {
    MatrixObj *m = (MatrixObj *)self.as.obj;
    Value rows = mx_new_list();
    for (int r = 0; r < m->rows; r++) {
        Value row = mx_new_list();
        for (int c = 0; c < m->cols; c++) mx_list_push(row, mx_number(m->data[r * m->cols + c]));
        mx_list_push(rows, row);
    }
    *out = rows;
    return MX_OK;
}

static int m_matrix_get(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 2 || args[0].type != VAL_NUMBER || args[1].type != VAL_NUMBER) {
        return arg_error(in, 0, "get() expects 2 numbers");
    }
    int r = (int)args[0].as.number;
    int c = (int)args[1].as.number;
    MatrixObj *m = (MatrixObj *)self.as.obj;
    if (r < 0) r += m->rows;
    if (c < 0) c += m->cols;
    if (r < 0 || r >= m->rows || c < 0 || c >= m->cols) {
        return arg_error(in, 0, "Matrix index out of range");
    }
    *out = mx_number(m->data[r * m->cols + c]);
    return MX_OK;
}

static int m_matrix_set(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 3 || args[0].type != VAL_NUMBER || args[1].type != VAL_NUMBER ||
        args[2].type != VAL_NUMBER) {
        return arg_error(in, 0, "set() expects 3 numbers");
    }
    int r = (int)args[0].as.number;
    int c = (int)args[1].as.number;
    MatrixObj *m = (MatrixObj *)self.as.obj;
    if (r < 0) r += m->rows;
    if (c < 0) c += m->cols;
    if (r < 0 || r >= m->rows || c < 0 || c >= m->cols) {
        return arg_error(in, 0, "Matrix index out of range");
    }
    m->data[r * m->cols + c] = args[2].as.number;
    *out = self;
    return MX_OK;
}

static int m_matrix_is_square(Interp *in, int argc, Value *args, Value self, Value *out) {
    MatrixObj *m = (MatrixObj *)self.as.obj;
    *out = mx_bool(m->rows == m->cols);
    return MX_OK;
}

static int m_matrix_trace(Interp *in, int argc, Value *args, Value self, Value *out) {
    MatrixObj *m = (MatrixObj *)self.as.obj;
    double total = 0.0;
    for (int i = 0; i < m->rows && i < m->cols; i++) total += m->data[i * m->cols + i];
    *out = mx_number(total);
    return MX_OK;
}

static int m_list_clear(Interp *in, int argc, Value *args, Value self, Value *out) {
    ((ListObj *)self.as.obj)->count = 0;
    *out = self;
    return MX_OK;
}

static int m_map_clear(Interp *in, int argc, Value *args, Value self, Value *out) {
    ((MapObj *)self.as.obj)->count = 0;
    *out = self;
    return MX_OK;
}

static const MethodEntry LIST_METHODS[] = {
    {"map", m_list_map}, {"filter", m_list_filter}, {"fold", m_list_fold},
    {"push", m_list_push}, {"pop", m_list_pop}, {"join", m_list_join},
    {"reverse", m_list_reverse}, {"slice", m_list_slice}, {"len", m_list_len},
    {"is_empty", m_list_is_empty}, {"first", m_list_first}, {"last", m_list_last},
    {"sum", m_list_sum}, {"contains", m_list_contains}, {"remove", m_list_remove},
    {"clear", m_list_clear},
    {NULL, NULL}
};

static const MethodEntry MAP_METHODS[] = {
    {"get", m_map_get}, {"set", m_map_set}, {"has", m_map_has},
    {"remove", m_map_remove}, {"keys", m_map_keys}, {"values", m_map_values},
    {"len", m_map_len}, {"size", m_map_len}, {"merge", m_map_merge},
    {"clear", m_map_clear},
    {NULL, NULL}
};

static int m_string_slice(Interp *in, int argc, Value *args, Value self, Value *out) {
    if (argc < 1 || args[0].type != VAL_NUMBER ||
        (argc > 1 && args[1].type != VAL_NUMBER)) {
        return arg_error(in, 0, "slice() expects numbers");
    }
    StringObj *s = (StringObj *)self.as.obj;
    int length = (int)s->length;
    int start = (int)args[0].as.number;
    int end = argc > 1 ? (int)args[1].as.number : length;
    if (start < 0) start += length;
    if (end < 0) end += length;
    if (start < 0) start = 0;
    if (end > length) end = length;
    if (end < start) end = start;
    *out = mx_string_n(s->chars + start, (size_t)(end - start));
    return MX_OK;
}

static const MethodEntry STRING_METHODS[] = {
    {"upper", m_string_upper}, {"lower", m_string_lower}, {"trim", m_string_trim},
    {"split", m_string_split}, {"replace", m_string_replace},
    {"starts_with", m_string_starts_with}, {"ends_with", m_string_ends_with},
    {"contains", m_string_contains}, {"index_of", m_string_index_of},
    {"chars", m_string_chars}, {"repeat", m_string_repeat},
    {"reverse", m_string_reverse}, {"len", m_string_len}, {"length", m_string_len},
    {"slice", m_string_slice}, {"substring", m_string_slice},
    {NULL, NULL}
};

static const MethodEntry MATRIX_METHODS[] = {
    {"transpose", m_matrix_transpose}, {"shape", m_matrix_shape},
    {"to_list", m_matrix_to_list}, {"get", m_matrix_get}, {"set", m_matrix_set},
    {"is_square", m_matrix_is_square}, {"trace", m_matrix_trace},
    {NULL, NULL}
};

int mx_builtin_method(Interp *in, Value target, const char *name, int argc, Value *args,
                      Value self, Value *out) {
    const MethodEntry *table = NULL;
    switch (target.type) {
        case VAL_LIST: table = LIST_METHODS; break;
        case VAL_MAP: table = MAP_METHODS; break;
        case VAL_STRING: table = STRING_METHODS; break;
        case VAL_MATRIX: table = MATRIX_METHODS; break;
        default:
            return arg_error(in, 0, "%s has no method \"%s\"", mx_type_name(target), name);
    }
    for (int i = 0; table[i].name; i++) {
        if (strcmp(table[i].name, name) == 0) {
            return table[i].fn(in, argc, args, target, out);
        }
    }
    return arg_error(in, 0, "%s has no method \"%s\"", mx_type_name(target), name);
}

/* ---------------------- 全局函数注册 ---------------------- */

typedef struct {
    const char *name;
    NativeFn fn;
} Builtin;

static const Builtin BUILTINS[] = {
    {"print", bf_print}, {"len", bf_len}, {"type_of", bf_type_of},
    {"str", bf_str}, {"repr", bf_repr}, {"num", bf_num}, {"int", bf_int},
    {"float", bf_float}, {"bool", bf_bool}, {"input", bf_input},
    {"assert", bf_assert}, {"error", bf_error}, {"range", bf_range},
    {"sum", bf_sum}, {"min", bf_min}, {"max", bf_max}, {"abs", bf_abs},
    {"floor", bf_floor}, {"ceil", bf_ceil}, {"round", bf_round},
    {"sqrt", bf_sqrt}, {"sin", bf_sin}, {"cos", bf_cos}, {"tan", bf_tan},
    {"ln", bf_ln}, {"log10", bf_log10}, {"exp", bf_exp}, {"pow", bf_pow},
    {"matrix", bf_matrix}, {"keys", bf_keys}, {"values", bf_values},
    {"sort", bf_sort}, {"sort_by", bf_sort_by}, {"map", bf_map},
    {"filter", bf_filter}, {"fold", bf_fold}, {"reduce", bf_reduce},
    {"join", bf_join}, {"split", bf_split}, {"replace", bf_replace},
    {"upper", bf_upper}, {"lower", bf_lower}, {"trim", bf_trim},
    {"starts_with", bf_starts_with}, {"ends_with", bf_ends_with},
    {"contains", bf_contains}, {"index_of", bf_index_of},
    {"read_file", bf_read_file}, {"write_file", bf_write_file},
    {NULL, NULL}
};

void mx_install_builtins(Interp *in) {
    for (int i = 0; BUILTINS[i].name; i++) {
        FunctionObj *fn = (FunctionObj *)mx_calloc(1, sizeof(FunctionObj));
        fn->type = OBJ_FUNCTION;
        fn->name = mx_strdup(BUILTINS[i].name);
        fn->is_native = 1;
        fn->native = BUILTINS[i].fn;
        Value value;
        value.type = VAL_FUNCTION;
        value.as.obj = (Obj *)fn;
        env_define(in->globals, BUILTINS[i].name, value);
    }
    env_define(in->globals, "pi", mx_number(3.14159265358979323846));
    env_define(in->globals, "e", mx_number(2.71828182845904523536));
}
