// MatrixLang —— 错误类型
//
// 语言的每一类失败都被规整成 MatrixError，方便 CLI / REPL 统一格式化输出。

export class MatrixError extends Error {
  constructor(message, line) {
    super(line == null ? message : message + ' (line ' + line + ')');
    this.name = 'MatrixError';
    this.line = line == null ? null : line;
  }
}

export class LexError extends MatrixError {
  constructor(message, line) {
    super(message, line);
    this.name = 'LexError';
  }
}

export class ParseError extends MatrixError {
  constructor(message, line) {
    super(message, line);
    this.name = 'ParseError';
  }
}

export class RuntimeErr extends MatrixError {
  constructor(message, line) {
    super(message, line);
    this.name = 'RuntimeError';
  }
}

export function asMatrixError(err) {
  if (err instanceof MatrixError) return err;
  const message = err && err.message ? err.message : String(err);
  return new RuntimeErr(message);
}
