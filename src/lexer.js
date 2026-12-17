// MatrixLang —— 词法分析器
//
// 把源码切成 token 流。规则：
//   * 换行是语句分隔符（类似 JS 的 ASI），分号可写可不写
//   * 行注释 //，块注释 /* */（支持嵌套）
//   * 字符串 '...' "..."，模板字符串用反引号并支持 ${{} 插值
//   * 数字支持 12 / 1.5 / 1e3
//   * 运算符按最长匹配切分，|> => ?? ?. .. 等均为独立 token

import { LexError } from './errors.js';

const BACKTICK = String.fromCharCode(96);

export const KEYWORDS = new Set([
  'let', 'const', 'fn', 'return', 'if', 'else', 'while', 'for', 'in',
  'break', 'continue', 'class', 'match', 'try', 'catch', 'finally',
  'throw', 'import', 'and', 'or', 'not', 'true', 'false', 'null', 'this', 'new'
]);

export const OPERATORS = [
  '|>', '=>', '==', '!=', '<=', '>=', '&&', '||', '??', '..', '->',
  '+=', '-=', '*=', '/=', '%=', '?.',
  '+', '-', '*', '/', '%', '!', '<', '>', '=',
  '(', ')', '[', ']', '{', '}', ',', '.', ';', ':', '|'
].sort((a, b) => b.length - a.length);

const isDigit = (c) => c >= '0' && c <= '9';
const isIdentStart = (c) => (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c === '_';
const isIdentPart = (c) => isIdentStart(c) || isDigit(c);
const isUpper = (c) => c >= 'A' && c <= 'Z';

export function tokenize(source, filename) {
  const tokens = [];
  let i = 0;
  let line = 1;
  let col = 1;

  const push = (type, value, tline, tcol) => {
    tokens.push({ type, value, line: tline, col: tcol, file: filename });
  };

  while (i < source.length) {
    const c = source[i];

    if (c === '\n') {
      push('newline', '\n', line, col);
      i++;
      line++;
      col = 1;
      continue;
    }
    if (c === '\r') { i++; continue; }
    if (c === ' ' || c === '\t') { i++; col++; continue; }

    // 行注释
    if (c === '/' && source[i + 1] === '/') {
      while (i < source.length && source[i] !== '\n') { i++; col++; }
      continue;
    }

    // 块注释（支持嵌套）
    if (c === '/' && source[i + 1] === '*') {
      const startLine = line;
      let depth = 1;
      i += 2;
      col += 2;
      while (i < source.length && depth > 0) {
        if (source[i] === '\n') { line++; col = 1; i++; continue; }
        if (source[i] === '/' && source[i + 1] === '*') { depth++; i += 2; col += 2; continue; }
        if (source[i] === '*' && source[i + 1] === '/') { depth--; i += 2; col += 2; continue; }
        i++;
        col++;
      }
      if (depth > 0) throw new LexError('Unterminated block comment', startLine);
      continue;
    }

    const tline = line;
    const tcol = col;

    // 数字
    if (isDigit(c)) {
      const n = readNumber(source, i);
      push('number', n.value, tline, tcol);
      i = n.next;
      col += n.raw.length;
      continue;
    }

    // 字符串
    if (c === '"' || c === "'") {
      const s = readString(source, i, line);
      push('string', s.value, tline, tcol);
      i = s.next;
      line = s.line;
      continue;
    }

    // 模板字符串
    if (c === BACKTICK) {
      const t = readTemplate(source, i, line);
      push('template', t.parts, tline, tcol);
      i = t.next;
      line = t.line;
      continue;
    }

    // 标识符 / 关键字
    if (isIdentStart(c)) {
      let j = i;
      while (j < source.length && isIdentPart(source[j])) j++;
      const word = source.slice(i, j);
      push(KEYWORDS.has(word) ? 'keyword' : 'identifier', word, tline, tcol);
      col += word.length;
      i = j;
      continue;
    }

    // 运算符（最长匹配）
    let matched = null;
    for (const op of OPERATORS) {
      if (source.startsWith(op, i)) { matched = op; break; }
    }
    if (matched) {
      push('operator', matched, tline, tcol);
      i += matched.length;
      col += matched.length;
      continue;
    }

    throw new LexError('Unexpected character "' + c + '"', line);
  }

  push('newline', '\n', line, col);
  push('eof', null, line, col);
  return tokens;
}

function readNumber(source, i) {
  const start = i;
  while (i < source.length && isDigit(source[i])) i++;
  // 小数点后必须紧跟数字，避免与 .. 范围运算符冲突
  if (source[i] === '.' && source[i + 1] !== '.' && isDigit(source[i + 1])) {
    i++;
    while (i < source.length && isDigit(source[i])) i++;
  }
  if (source[i] === 'e' || source[i] === 'E') {
    let j = i + 1;
    if (source[j] === '+' || source[j] === '-') j++;
    if (isDigit(source[j])) {
      j++;
      while (j < source.length && isDigit(source[j])) j++;
      i = j;
    }
  }
  const raw = source.slice(start, i);
  return { raw, value: Number(raw), next: i };
}

function readEscape(source, i) {
  const e = source[i + 1];
  switch (e) {
    case 'n': return { text: '\n', next: i + 2 };
    case 't': return { text: '\t', next: i + 2 };
    case 'r': return { text: '\r', next: i + 2 };
    case '0': return { text: '\0', next: i + 2 };
    case '\\': return { text: '\\', next: i + 2 };
    case '"': return { text: '"', next: i + 2 };
    case "'": return { text: "'", next: i + 2 };
    case 'x': {
      const hex = source.substr(i + 2, 2);
      const code = parseInt(hex, 16);
      if (Number.isNaN(code)) throw new LexError('Invalid hex escape');
      return { text: String.fromCharCode(code), next: i + 4 };
    }
    case 'u': {
      if (source[i + 2] === '{') {
        const end = source.indexOf('}', i + 3);
        if (end === -1) throw new LexError('Invalid unicode escape');
        const code = parseInt(source.slice(i + 3, end), 16);
        return { text: String.fromCodePoint(code), next: end + 1 };
      }
      const hex = source.substr(i + 2, 4);
      const code = parseInt(hex, 16);
      if (Number.isNaN(code)) throw new LexError('Invalid unicode escape');
      return { text: String.fromCharCode(code), next: i + 6 };
    }
    case '':
      throw new LexError('Unterminated escape sequence');
    default:
      return { text: e, next: i + 2 };
  }
}

function readString(source, i, line) {
  const quote = source[i];
  i++;
  let out = '';
  let curLine = line;
  while (i < source.length && source[i] !== quote) {
    const ch = source[i];
    if (ch === '\\') {
      const r = readEscape(source, i);
      out += r.text;
      i = r.next;
      continue;
    }
    if (ch === '\n') curLine++;
    out += ch;
    i++;
  }
  if (i >= source.length) throw new LexError('Unterminated string literal', line);
  return { value: out, next: i + 1, line: curLine };
}

function readTemplate(source, i, line) {
  i++; // 跳过起始反引号
  const parts = [];
  let cur = '';
  let curLine = line;
  while (i < source.length) {
    const c = source[i];
    if (c === BACKTICK) {
      if (cur.length > 0) parts.push({ kind: 'str', value: cur });
      return { parts, next: i + 1, line: curLine };
    }
    if (c === '\\') {
      const r = readEscape(source, i);
      cur += r.text;
      i = r.next;
      continue;
    }
    if (c === '$' && source[i + 1] === '{') {
      if (cur.length > 0) { parts.push({ kind: 'str', value: cur }); cur = ''; }
      let depth = 1;
      let j = i + 2;
      const start = j;
      while (j < source.length && depth > 0) {
        const ch = source[j];
        if (ch === '{') { depth++; j++; continue; }
        if (ch === '}') { depth--; j++; continue; }
        if (ch === '"' || ch === "'") {
          const s = readString(source, j, curLine);
          j = s.next;
          continue;
        }
        if (ch === '\n') curLine++;
        j++;
      }
      if (depth > 0) throw new LexError('Unterminated interpolation in template string', line);
      parts.push({ kind: 'expr', value: source.slice(start, j - 1) });
      i = j;
      continue;
    }
    if (c === '\n') curLine++;
    cur += c;
    i++;
  }
  throw new LexError('Unterminated template string', line);
}
