# MatrixLang

**MatrixLang —— 一门多范式（脚本 + 函数式）编程语言**

> 版本：`0.1.0`　许可证：MIT　运行时：C11 解释器

MatrixLang 是一门以 C11 实现的轻量级动态类型脚本语言，融合了脚本式命令式、函数式与简单的面向对象特性。它原生支持列表、映射、矩阵、模式匹配、管道运算符与异常处理，适合作为教学、原型验证与嵌入式脚本的实验平台。

---

## 特性一览

| 类别 | 能力 |
| --- | --- |
| 变量与函数 | `let` / 常量绑定、`fn` 具名函数、`|x| expr` lambda、闭包 |
| 数据类型 | `nil`、布尔、数字、字符串、列表、映射、**矩阵**、函数、类、实例 |
| 控制流 | `if` / `while` / `for ... in`、`break` / `continue` |
| 面向对象 | `class`、字段、`init` 构造、`this`、实例方法（0.1 暂无继承） |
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
mx version                     # 打印版本
mx help                        # 打印帮助
```

REPL 中输入 `.exit` 退出，`.help` 查看命令。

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

> 注：0.1 版本暂未实现类继承，公共行为建议用自由函数 + `match` 实现，见 [programs/oop_shapes.mx](programs/oop_shapes.mx)。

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
│   ├── main.c            # CLI 入口与交互式 REPL
│   ├── lexer.c           # 词法分析（token 生成）
│   ├── parser.c          # 语法分析（token -> AST）
│   ├── interp.c          # 树遍历解释器（含作用域、调用、匹配）
│   ├── builtins.c        # 内建函数与方法
│   ├── value.c           # 值/对象模型与分配器
│   └── module.c          # 模块加载
├── lib/                  # 标准库（.mx 实现）
│   ├── math.mx           # gcd/lcm/factorial/prime/mean/median/...
│   ├── text.mx           # words/title_case/snake_case/camel_case
│   └── matrix.mx         # identity/zeros/...
├── programs/             # 示例程序
│   ├── hello.mx
│   ├── kitchen_sink.mx  # 特性总览
│   ├── oop_shapes.mx     # 类与实例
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

值模型采用 tagged union：`Value` 持有类型标签 + 联合体（布尔 / 数字 / `Obj*`），字符串、列表、映射、矩阵、函数、类、实例均为堆对象。分配器为进程退出时统一回收的 arena 风格（`mx_alloc` / `mx_runtime_shutdown`），0.1 版本不做细粒度 GC。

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
- [ ] 类继承与多态
- [ ] 标准库扩充（IO、文件、时间）
- [ ] 细粒度垃圾回收
- [ ] 性能剖析与优化
