/* ============================================================
 * tests/test_mx.c —— MatrixLang 解释器测试套件
 * 用法：mx-tests [目录]
 * ============================================================ */
#include "mx.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_pass = 0;
static int g_fail = 0;

static void pass(const char *name) {
    g_pass++;
    printf("  ok   %s\n", name);
}

static void fail(const char *name, const char *detail) {
    g_fail++;
    printf("  FAIL %s\n       %s\n", name, detail);
}

static void eval_equals(Interp *in, const char *name, const char *source, const char *expected) {
    Value out = mx_nil();
    int st = mx_run_source(in, source, "<test>", &out);
    if (st != MX_OK) {
        char buffer[512];
        mx_error_format(&in->err, "<test>", buffer, sizeof(buffer));
        fail(name, buffer);
        return;
    }
    StrBuf sb;
    sb_init(&sb);
    mx_to_string(out, &sb);
    if (strcmp(sb.data, expected) == 0) {
        pass(name);
    } else {
        char detail[512];
        snprintf(detail, sizeof(detail), "expected \"%s\" but got \"%s\"", expected, sb.data);
        fail(name, detail);
    }
}

static void eval_error(Interp *in, const char *name, const char *source, const char *fragment) {
    Value out = mx_nil();
    int st = mx_run_source(in, source, "<test>", &out);
    if (st == MX_OK) {
        fail(name, "expected an error but the program succeeded");
        return;
    }
    char buffer[512];
    mx_error_format(&in->err, "<test>", buffer, sizeof(buffer));
    if (strstr(buffer, fragment) != NULL) {
        pass(name);
    } else {
        char detail[640];
        snprintf(detail, sizeof(detail), "expected error containing \"%s\" but got \"%s\"",
                 fragment, buffer);
        fail(name, detail);
    }
}

int main(int argc, char **argv) {
    Interp *in = mx_interp_new();
    in->root_dir = mx_strdup(argc > 1 ? argv[1] : ".");
    in->out = stderr; /* 测试期间不污染 stdout */

    printf("MatrixLang test suite\n");

    printf("\n[arithmetic & literals]\n");
    eval_equals(in, "integer math", "1 + 2 * 3", "7");
    eval_equals(in, "float math", "1 / 4", "0.25");
    eval_equals(in, "modulo", "17 % 5", "2");
    eval_equals(in, "unary minus", "-3 + 1", "-2");
    eval_equals(in, "comparison", "3 < 4", "true");
    eval_equals(in, "string equality", "\"ab\" == \"ab\"", "true");
    eval_equals(in, "deep equality", "[1, [2]] == [1, [2]]", "true");
    eval_equals(in, "boolean operators", "true and not false", "true");
    eval_equals(in, "nullish operator", "null ?? \"fallback\"", "fallback");
    eval_equals(in, "template literal", "\"n=\" + str(42)", "n=42");

    printf("\n[variables]\n");
    eval_equals(in, "let binding", "let x = 5; x + 1", "6");
    eval_equals(in, "reassignment", "let x = 5; x = x * 2; x", "10");
    eval_equals(in, "const binding", "const k = 7; k", "7");
    eval_error(in, "const rejects assignment", "const k = 7; k = 8;", "constant");
    eval_error(in, "undefined variable", "missing_name", "Undefined variable");
    eval_equals(in, "type annotation", "let x: number = 3; x", "3");
    eval_error(in, "type annotation enforced", "let x: number = \"text\";", "expects number");

    printf("\n[functions]\n");
    eval_equals(in, "function call", "fn add(a, b) { return a + b; } add(2, 3)", "5");
    eval_equals(in, "recursion", "fn fact(n) { if (n <= 1) { return 1; } return n * fact(n - 1); } fact(5)", "120");
    eval_equals(in, "default parameter",
                "fn greet(name = \"world\") { return \"hi \" + name; } greet()", "hi world");
    eval_equals(in, "named argument",
                "fn pair(a, b) { return str(a) + \":\" + str(b); } pair(b: 2, a: 1)", "1:2");
    eval_equals(in, "closure", "fn adder(n) { return |x| x + n; } let f = adder(10); f(5)", "15");
    eval_equals(in, "lambda expression", "let sq = |x| x * x; sq(6)", "36");
    eval_equals(in, "block lambda returns last expression",
                "let f = |x| { let y = x * 2; y + 1 }; f(3)", "7");
    eval_error(in, "too many arguments", "fn one(a) { return a; } one(1, 2)", "Too many arguments");
    eval_error(in, "missing argument", "fn two(a, b) { return a; } two(1)", "Missing argument");

    printf("\n[collections]\n");
    eval_equals(in, "list literal", "[1, 2, 3]", "[1, 2, 3]");
    eval_equals(in, "list index", "[10, 20, 30][1]", "20");
    eval_equals(in, "negative index", "[10, 20, 30][-1]", "30");
    eval_equals(in, "list length", "len([1, 2, 3])", "3");
    eval_equals(in, "map method", "[1, 2, 3].map(|x| x * 2)", "[2, 4, 6]");
    eval_equals(in, "filter method", "[1, 2, 3, 4].filter(|x| x > 2)", "[3, 4]");
    eval_equals(in, "fold method", "[1, 2, 3].fold(0, |a, b| a + b)", "6");
    eval_equals(in, "reduce function", "reduce([1, 2, 3], |a, b| a + b)", "6");
    eval_equals(in, "sort function", "sort([3, 1, 2])", "[1, 2, 3]");
    eval_equals(in, "sort_by function", "sort_by([3, 1, 2], |x| -x)", "[3, 2, 1]");
    eval_equals(in, "list concat", "[1] + [2]", "[1, 2]");
    eval_equals(in, "map literal", "{a: 1, b: 2}", "{a: 1, b: 2}");
    eval_equals(in, "map field access", "let m = {a: 7}; m.a", "7");
    eval_equals(in, "map index", "let m = {a: 7}; m[\"a\"]", "7");
    eval_equals(in, "map keys", "let m = {a: 1, b: 2}; m.keys()", "[a, b]");
    eval_equals(in, "map assignment", "let m = {a: 1}; m.a = 2; m.a", "2");
    eval_equals(in, "nested map", "let m = {outer: {inner: 5}}; m.outer.inner", "5");

    printf("\n[pipeline]\n");
    eval_equals(in, "pipe into filter", "[1, 2, 3, 4] |> filter(|x| x % 2 == 0)", "[2, 4]");
    eval_equals(in, "pipe chain",
                "[1, 2, 3, 4] |> map(|x| x * 2) |> filter(|x| x > 4)", "[6, 8]");
    eval_equals(in, "pipe into map function", "[1, 2] |> map(|x| x + 1)", "[2, 3]");

    printf("\n[control flow]\n");
    eval_equals(in, "if else", "let x = 3; if (x > 2) { \"big\" } else { \"small\" }", "big");
    eval_equals(in, "while loop",
                "let i = 0; while (i < 4) { i = i + 1; } i", "4");
    eval_equals(in, "for loop over range", "let s = 0; for i in range(1, 4) { s = s + i; } s", "6");
    eval_equals(in, "for loop over list", "let s = \"\"; for c in [\"a\", \"b\"] { s = s + c; } s", "ab");
    eval_equals(in, "break", "let i = 0; while (true) { i = i + 1; if (i > 2) { break; } } i", "3");
    eval_equals(in, "continue",
                "let s = 0; for i in range(1, 5) { if (i == 3) { continue; } s = s + i; } s", "7");
    eval_equals(in, "destructuring loop",
                "let s = 0; for [a, b] in [[1, 2], [3, 4]] { s = s + a + b; } s", "10");

    printf("\n[classes]\n");
    eval_equals(in, "class instance",
                "class P { let x = 0; fn init(x) { this.x = x; } } let p = P(3); p.x", "3");
    eval_equals(in, "method call",
                "class P { let x = 1; fn init(x) { this.x = x; } fn get() { return this.x; } } "
                "let p = P(9); p.get()", "9");
    eval_equals(in, "field default",
                "class P { let x = 42; } let p = P(); p.x", "42");
    eval_error(in, "unknown field", "class P { let x = 1; } let p = P(); p.y", "no field");

    printf("\n[inheritance & polymorphism]\n");
    eval_equals(in, "inherit field",
                "class A { let x = 1; } class B extends A { let y = 2; } "
                "let b = B(); str(b.x) + str(b.y)", "12");
    eval_equals(in, "inherit method",
                "class A { fn who() { return \"A\"; } } class B extends A {} "
                "B().who()", "A");
    eval_equals(in, "method override",
                "class A { fn who() { return \"A\"; } } "
                "class B extends A { fn who() { return \"B\"; } } B().who()", "B");
    eval_equals(in, "super method call",
                "class A { fn who() { return \"A\"; } } "
                "class B extends A { fn who() { return super.who() + \"B\"; } } B().who()", "AB");
    eval_equals(in, "super field access",
                "class A { let x = 5; } "
                "class B extends A { fn read() { return super.x; } } B().read()", "5");
    eval_equals(in, "virtual dispatch via base variable",
                "class A { fn who() { return \"A\"; } } "
                "class B extends A { fn who() { return \"B\"; } } "
                "let a = B(); a.who()", "B");
    eval_equals(in, "inherited init via super",
                "class A { let x = 0; fn init(x) { this.x = x; } } "
                "class B extends A { let y = 0; fn init(x, y) { super.init(x); this.y = y; } } "
                "let b = B(3, 4); str(b.x) + str(b.y)", "34");
    eval_equals(in, "is_a subclass",
                "class A {} class B extends A {} is_a(B(), A)", "true");
    eval_equals(in, "is_a self",
                "class A {} is_a(A(), A)", "true");
    eval_equals(in, "is_a unrelated",
                "class A {} class B {} is_a(B(), A)", "false");
    eval_equals(in, "polymorphic class pattern",
                "class A { let x = 1; } class B extends A {} "
                "match B() { A(x) => str(x), _ => \"?\" }", "1");
    eval_equals(in, "pattern binds inherited field",
                "class A { let x = 5; } class B extends A { let y = 2; } "
                "match B() { B(x) => str(x), _ => \"?\" }", "5");
    eval_error(in, "super without parent",
               "class A { fn f() { return super.f(); } } A().f()", "no super class");
    eval_error(in, "super outside method",
               "super.who()", "only available inside methods");

    printf("\n[match]\n");
    eval_equals(in, "match literal", "match 2 { 1 => \"one\", 2 => \"two\", _ => \"other\" }", "two");
    eval_equals(in, "match alternatives", "match 5 { 1 | 2 | 5 => \"hit\", _ => \"miss\" }", "hit");
    eval_equals(in, "match string", "match \"a\" { \"a\" => \"A\", _ => \"?\" }", "A");
    eval_equals(in, "match list", "match [1, 2] { [a, b] => str(a + b), _ => \"?\" }", "3");
    eval_equals(in, "match map", "match {a: 1} { {a: v} => str(v), _ => \"?\" }", "1");
    eval_equals(in, "match wildcard", "match 99 { 1 => \"one\", _ => \"fallback\" }", "fallback");
    eval_equals(in, "match class pattern",
                "class P { let x = 0; fn init(x) { this.x = x; } } "
                "match P(4) { P(x) => str(x), _ => \"?\" }", "4");
    eval_error(in, "match without case", "match 7 { 1 => \"one\" }", "No match found");

    printf("\n[errors]\n");
    eval_equals(in, "catch runtime error",
                "try { let x = 1 + \"two\"; } catch e { e.message }",
                "Cannot add number and string");
    eval_equals(in, "catch thrown value", "try { throw \"boom\"; } catch e { e }", "boom");
    eval_equals(in, "finally runs",
                "let log = \"\"; try { throw \"x\"; } catch e { log = \"caught\"; } finally { log = log + \"!\"; } log",
                "caught!");
    eval_error(in, "uncaught throw", "throw \"kaboom\";", "kaboom");
    eval_error(in, "type error on call", "let x = 5; x();", "not callable");

    printf("\n[matrices]\n");
    eval_equals(in, "matrix creation", "matrix([[1, 2], [3, 4]])", "[[1, 2], [3, 4]]");
    eval_equals(in, "matrix shape", "matrix([[1, 2, 3], [4, 5, 6]]).shape()", "[2, 3]");
    eval_equals(in, "matrix transpose",
                "matrix([[1, 2], [3, 4]]).transpose()", "[[1, 3], [2, 4]]");
    eval_equals(in, "matrix multiply",
                "matrix([[1, 2], [3, 4]]) * matrix([[1, 0], [0, 1]])", "[[1, 2], [3, 4]]");
    eval_equals(in, "matrix get", "matrix([[1, 2], [3, 4]]).get(1, 0)", "3");
    eval_equals(in, "matrix scale", "matrix([[1, 2]]) * 3", "[[3, 6]]");
    eval_error(in, "matrix shape mismatch",
               "matrix([[1, 2]]) * matrix([[1, 2]])", "shapes do not match");

    printf("\n[modules]\n");
    eval_equals(in, "import module",
                "import \"lib/math.mx\" as m; m.gcd(84, 36)", "12");
    eval_equals(in, "import by basename",
                "import \"lib/math.mx\"; math.factorial(5)", "120");
    eval_error(in, "missing module", "import \"lib/nope.mx\";", "Module not found");

    printf("\n[builtins]\n");
    eval_equals(in, "type_of", "type_of(1)", "number");
    eval_equals(in, "type_of string", "type_of(\"x\")", "string");
    eval_equals(in, "str conversion", "str(1 + 1)", "2");
    eval_equals(in, "num conversion", "num(\"3.5\")", "3.5");
    eval_equals(in, "int conversion", "int(3.9)", "3");
    eval_equals(in, "abs", "abs(-4)", "4");
    eval_equals(in, "max of list", "max([3, 9, 2])", "9");
    eval_equals(in, "sqrt", "sqrt(16)", "4");
    eval_equals(in, "round", "round(2.6)", "3");
    eval_equals(in, "range", "range(0, 3)", "[0, 1, 2]");
    eval_equals(in, "string split", "\"a,b\".split(\",\")", "[a, b]");
    eval_equals(in, "string upper", "\"ab\".upper()", "AB");
    eval_equals(in, "string contains", "\"abc\".contains(\"b\")", "true");
    eval_equals(in, "string slice", "\"hello\".slice(1, 3)", "el");
    eval_equals(in, "list join", "[\"a\", \"b\"].join(\"-\")", "a-b");
    eval_equals(in, "assert passes", "assert(1 == 1); \"ok\"", "ok");
    eval_error(in, "assert fails", "assert(1 == 2);", "Assertion failed");

    printf("\n[extended stdlib: io/file/time]\n");
    eval_equals(in, "write returns null", "write(\"x\"); \"ok\"", "ok");
    eval_equals(in, "path_join", "path_join(\"a\", \"b\", \"c.txt\")", "a/b/c.txt");
    eval_equals(in, "clock non-negative", "clock() >= 0", "true");
    eval_equals(in, "now_ms positive", "now_ms() > 0", "true");
    eval_equals(in, "strftime epoch", "strftime(\"%Y\", 0)", "1970");
    eval_equals(in, "time_parts year", "time_parts(0).year", "1970");
    eval_equals(in, "time_parts fields", "time_parts(0).month", "1");
    eval_equals(in, "make_dir and is_dir",
                "make_dir(\"/tmp/mx_testdir\"); is_dir(\"/tmp/mx_testdir\")", "true");
    eval_equals(in, "file_size missing", "file_size(\"/tmp/no_such_file_xyz\")", "-1");
    eval_equals(in, "read_lines",
                "write_lines(\"/tmp/mx_lines.txt\", [\"a\", \"b\"]); "
                "read_lines(\"/tmp/mx_lines.txt\").join(\",\")", "a,b");
    eval_equals(in, "append_file",
                "write_file(\"/tmp/mx_append.txt\", \"a\"); "
                "append_file(\"/tmp/mx_append.txt\", \"b\"); "
                "read_file(\"/tmp/mx_append.txt\")", "ab");
    eval_equals(in, "list_dir type", "type_of(list_dir(\"/tmp\"))", "list");

    printf("\n[garbage collection]\n");
    eval_equals(in, "gc_stats initial", "let s = gc_stats(); s.allocations > 0", "true");
    eval_equals(in, "gc_stats fields", "let s = gc_stats(); s.enabled", "true");
    eval_equals(in, "gc_collect returns cumulative",
                "gc_collect() >= 0", "true");
    eval_equals(in, "gc releases collected objects",
                "let c0 = gc_stats().collected; "
                "let i = 0; "
                "while (i < 50) { let tmp = [i, i+1]; tmp = null; i = i + 1; } "
                "gc_stats().collected > c0", "true");
    eval_equals(in, "gc cascade frees inner refs",
                "let f0 = gc_stats().bytes_freed; "
                "let x = [1, 2, 3]; x = null; "
                "gc_stats().bytes_freed > f0", "true");
    eval_equals(in, "gc_release manual",
                "let c0 = gc_stats().collected; let x = [1]; gc_release(x); "
                "gc_stats().collected > c0", "true");
    eval_error(in, "gc_release needs arg", "gc_release();", "expects a value");

    printf("\n[profiling]\n");
    eval_equals(in, "benchmark returns elapsed",
                "fn zero() { return 0; } benchmark(zero, 10) >= 0", "true");
    eval_equals(in, "benchmark with args",
                "fn inc(x) { return x + 1; } benchmark(inc, 5, 1) >= 0", "true");
    eval_error(in, "benchmark needs fn and count",
               "benchmark(1, 2);", "expects a function");
    eval_equals(in, "gc_stats arena fields", "gc_stats().arena_allocs > 0", "true");
    eval_equals(in, "profile_report default empty", "profile_report()", "");

    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    mx_interp_free(in);
    mx_runtime_shutdown();
    return g_fail == 0 ? 0 : 1;
}
