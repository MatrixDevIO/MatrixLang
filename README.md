# MatrixLang

**MatrixLang —— 一门多范式（脚本 + 函数式）编程语言**

> 版本：`0.2.0`　许可证：MIT　运行时：C11 解释器

MatrixLang 是一门以 C11 实现的轻量级动态类型脚本语言，融合了脚本式命令式、函数式与简单的面向对象特性。它原生支持列表、映射、矩阵、模式匹配、管道运算符与异常处理，适合作为教学、原型验证与嵌入式脚本的实验平台。

---

## 特性一览

| 类别 | 能力 |
| --- | --- |
| 变量与函数 | `let` / 常量绑定、`fn` 具名函数、`|x| expr` lambda、闭包 |
| 数据类型 | `nil`、布尔、数字、字符串、列表、映射、**矩阵**、函数、类、实例 |
| 控制流 | `if` / `while` / `for ... in`、`break` / `continue` |
| 面向对象 | `class`、字段、`init` 构造、`this`、`extends` 继承、`super`、多态、`is_a` |
| 函数式 | 高阶函数（`map` / `filter` / `fold` / `sort_by`）、管道 `|>`、`??` 空值合并 |
| 模式匹配 | `match`：字面量、或模式 `|`、列表、映射、类解构、通配符 `_`、守卫 `if` |
| 错误处理 | `try / catch / finally`、`throw`、`assert`、`error()` |
| 模块 | `import "path.mx" as name`、可导入标准库 |
| 标准库 | 内建数学/字符串/列表/矩阵操作，`lib/math.mx`、`lib/text.mx`、`lib/matrix.mx` |
| 工具 | 交互式 REPL、`mx check` 语法检查、单元测试运行器 |

---

## 快速开始

### 构建

MatrixLang 提供两种构建方式：

**Windows（MSVC）**

```powershell
.\build.ps1            # 构建 build\mx.exe 与 build\mx-tests.exe
.\build.ps1 -Clean     # 先清理 build 目录
```

脚本会自动定位 `vcvars64.bat` 并调用 `cl.exe`（需安装 Visual Studio，含 C++ 桌面开发组件）。

**Unix / GNU Make**

```bash
make            # 构建 build/mx 与 build/mx-tests
make run        # 运行 programs/hello.mx
make test       # 运行测试
make clean      # 清理
```

### 运行

```bash
mx run programs/hello.mx      # 运行程序
mx programs/hello.mx          # 等价简写
mx repl                        # 进入交互式 REPL
mx check programs/hello.mx     # 仅做语法检查
mx profile programs/hello.mx   # 运行并报告分阶段耗时
mx version                     # 打印版本
mx help                        # 打印帮助
```

REPL 中输入 `.exit` 退出，`.help` 查看命令。

### 打包为独立 exe

`mx compile` 把任意 `.mx` 脚本打包成**脱离 mx 解释器、也无需任何 C 编译器**即可运行的独立可执行文件。原理是复制解释器二进制本体，并把脚本源码附加到文件尾部（追加长度与魔数标记）；打包后的 exe 启动时自动识别尾部内嵌脚本并直接执行。整个过程是纯文件操作，不调用 `cl` / `gcc` / `clang`。

```bash
mx compile programs/hello.mx                   # 默认输出 hello.exe
mx compile programs/hello.mx -o build/app.exe  # 指定输出路径
```

打包后的 exe 直接运行即可，无需本机安装 Visual Studio 或任何编译工具链：

```bash
./build/app.exe
# Hello, Matrix!
# version 0.1
# Hi, world
# ...
```

> 打包后的 exe 会直接运行内嵌脚本，不再接受 `run` / `check` 等 CLI 子命令；命令行参数仍可通过 `args()` 读取。

---

## 示例

### 第一个程序

```mx
let name = "Matrix";
print("Hello, " + name + "!");

fn greet(who) {
    return "Hi, " + who;
}
print(greet("world"));

let double = |x| x * 2;
print(double(21));                       // 42

let numbers = [1, 2, 3, 4, 5];
let squares = numbers.map(|n| n * n);
print(squares |> filter(|n| n > 5));    // [9, 16, 25]
```

### 类与面向对象

```mx
class Point {
    let x = 0;
    let y = 0;

    fn init(x, y) {
        this.x = x;
        this.y = y;
    }

    fn norm2() {
        return this.x * this.x + this.y * this.y;
    }
}

let p = Point(3, 4);
print(p.norm2());          // 25
```

> 类继承与 `super` 用法见「0.2 新增特性」一节及 [programs/inheritance_demo.mx](programs/inheritance_demo.mx)。

### 模式匹配

```mx
fn describe(value) {
    return match value {
        0        => "zero",
        1 | 2 | 3 => "small",
        [a, b]   => "pair " + str(a) + "," + str(b),
        {name: n} => "record " + n,
        Point(x, y) => "point " + str(x) + "," + str(y),
        _        => "other"
    };
}
```

### 函数式管线

```mx
let orders = [
    {id: 1, customer: "ada",   amount: 120, region: "east"},
    {id: 2, customer: "linus",  amount: 80,  region: "west"}
];

let big = orders |> filter(|o| o.amount >= 100);
let sum = orders.fold(0, |acc, o| acc + o.amount);
print(sum);
```

### 错误处理

```mx
try {
    throw "boom";
} catch err {
    print("caught: " + err);
} finally {
    print("always runs");
}
```

### 使用标准库

```mx
import "lib/math.mx" as math;

print(math.gcd(12, 18));        // 6
print(math.is_prime(17));       // true
print(math.factorial(5));       // 120
```

---

## 项目结构

```
MatrixLang/
├── include/mx.h          # 值模型、token、AST、作用域、解释器公共接口
├── src/
│   ├── main.c            # CLI 入口、REPL 与 profile 命令
│   ├── lexer.c           # 词法分析（token 生成）
│   ├── parser.c          # 语法分析（token -> AST）
│   ├── interp.c          # 树遍历解释器（含作用域、调用、匹配、GC 绑定点）
│   ├── builtins.c        # 内建函数与方法（文件/时间/GC/剖析）
│   ├── value.c           # 值/对象模型、分块 arena 与引用计数 GC
│   ├── module.c          # 模块加载
│   └── syswin.c          # Windows 平台实现（计时/目录扫描）
├── lib/                  # 标准库（.mx 实现）
│   ├── math.mx           # gcd/lcm/factorial/prime/mean/median/...
│   ├── text.mx           # words/title_case/snake_case/camel_case
│   ├── matrix.mx         # identity/zeros/...
│   ├── io.mx             # read_or/write/mkdir_all/extname
│   └── time.mx           # format/timer/duration
├── programs/             # 示例程序
│   ├── hello.mx
│   ├── kitchen_sink.mx  # 特性总览
│   ├── oop_shapes.mx     # 类与实例
│   ├── inheritance_demo.mx  # 继承与多态
│   ├── stdlib_io_time_demo.mx # IO/文件/时间
│   ├── gc_demo.mx        # 垃圾回收
│   ├── perf_demo.mx      # 性能剖析
│   ├── functional_pipeline.mx
│   ├── error_handling.mx
│   ├── algorithms.mx
│   └── stdlib_demo.mx
├── tests/test_mx.c       # 单元测试运行器
├── Makefile              # Unix / GNU Make 构建
├── build.ps1             # Windows / MSVC 构建脚本
└── package.json          # 项目元信息
```

---

## 语言实现架构

解释器采用经典的**树遍历（tree-walking）**架构，分为四层：

1. **词法分析** — `mx_tokenize()` 将源码切分为 token（数字、字符串、模板、标识符、关键字、运算符、换行）。
2. **语法分析** — `mx_parse()` 将 token 流构建为 AST（表达式 `Expr` + 语句 `Stmt`）。
3. **解释执行** — `mx_run_source()` / `mx_eval_expr()` 递归求值 AST，借助哈希表作用域 `Env`（带父指针的链式作用域）实现闭包。
4. **内建与模块** — `mx_install_builtins()` 注册原生函数与方法；`mx_load_module()` 处理 `import`。

值模型采用 tagged union：`Value` 持有类型标签 + 联合体（布尔 / 数字 / `Obj*`），字符串、列表、映射、矩阵、函数、类、实例均为堆对象。分配器为**分块 arena**（`mx_alloc` / `mx_runtime_shutdown`，进程退出时统一回收），配合引用计数的细粒度逻辑回收：对象归零时级联释放内部引用，对象自身内存由 arena 兜底，兼顾安全性与可观测性。

---

## 运行测试

```bash
make test                # Unix
build\mx-tests.exe .     # Windows
```

测试运行器位于 [tests/test_mx.c](tests/test_mx.c)，会遍历给定路径执行断言用例。

---

## 路线图

- [x] 基础词法 / 语法 / 解释器
- [x] 类、实例与模式匹配
- [x] 矩阵内建与模块系统
- [x] 类继承与多态
- [x] 标准库扩充（IO、文件、时间）
- [x] 细粒度垃圾回收
- [x] 性能剖析与优化

---

## 0.2 新增特性

### 类继承与多态

```mx
class Shape {
    let name = "shape";
    fn init(name) { this.name = name; }
    fn area() { return 0; }
    fn describe() { return this.name + " area=" + str(this.area()); }
}

class Circle extends Shape {
    let r = 1;
    fn init(r) { super.init("circle"); this.r = r; }
    fn area() { return pi * this.r * this.r; }
}

let s = Circle(2);
print(s.describe());        // 动态分派 -> circle area=12.56...
print(is_a(s, Shape));      // true，沿继承链判断
```

- `class B extends A` 声明继承；子类继承父类字段与方法，可重写方法实现多态。
- `super.method()` 调用父类方法，`super.field` 读父类字段；`super` 相对于
  **定义方法的类**解析，因此继承来的方法里 `super` 仍指向定义类的父类。
- `is_a(instance, Class)` 沿继承链判断类型。
- 类模式匹配对多态生效：`Circle` 实例可匹配 `Shape(x)` 模式并绑定继承字段。
- 完整示例见 [programs/inheritance_demo.mx](programs/inheritance_demo.mx)。

### 标准库扩充（IO、文件、时间）

新增内建函数：

| 类别 | 函数 |
| --- | --- |
| 输出 | `write(...)`（不换行）、`eprint(...)`（标准错误） |
| 文件 | `append_file`、`read_lines`、`write_lines`、`file_size` |
| 目录 | `list_dir(path)`、`make_dir(path)`、`is_dir(path)`、`path_join(...)` |
| 时间 | `clock()`、`now_ms()`、`time_parts([epoch])`、`strftime(fmt[, epoch])` |
| 系统 | `args()`（命令行参数列表） |

新增 `.mx` 标准库模块：[lib/io.mx](lib/io.mx)（`read_or`/`write`/`mkdir_all`/`extname`）、
[lib/time.mx](lib/time.mx)（`format`/`now_parts`/`timer`/`duration`）。

完整示例见 [programs/stdlib_io_time_demo.mx](programs/stdlib_io_time_demo.mx)。

### 细粒度垃圾回收

采用「**引用计数归零即级联回收 + arena 兜底**」的渐进式方案：

- 所有堆对象统一带 `ref_count`，由 GC 追踪表登记；
- 变量覆盖、容器槽位/字段覆盖时释放旧值（`mx_release_if_distinct` 避免自赋值误回收）；
- `ref_count` 归 0 时递归释放其内部引用（list 项 / map 值 / 实例字段）；
- 对象自身内存仍由 arena 在进程退出时统一释放，**绝不产生悬空指针**。

可观测接口：

```mx
let s = gc_stats();
// { allocations, live, collected, bytes_freed, enabled, arena_allocs, mallocs }
gc_collect();       // 返回累计回收对象数
gc_release(value);  // 手动释放一个引用（高级用法）
```

完整示例见 [programs/gc_demo.mx](programs/gc_demo.mx)。

### 性能剖析与优化

- `mx profile <file.mx>`：分阶段报告读取 / 解析 / 执行耗时及 GC 与分配器统计；
- `benchmark(fn, n[, args...])`：函数级 micro-benchmark，返回耗时（秒）；
- `monotonic()`、`clock()`：单调时钟与 CPU 时间；`profile_report()` 读取最近一次报告。
- 分配器优化为**分块 arena**：实测 `fib(22)` 从约 0.052s 降至约 0.027s（约 2×），
  每约 1200+ 次 `mx_alloc` 才触发一次底层 `malloc`。

完整示例见 [programs/perf_demo.mx](programs/perf_demo.mx)。
