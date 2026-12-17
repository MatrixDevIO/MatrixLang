// MatrixLang —— 运行时值模型
//
// 所有值都是一个 { type, value } 的普通对象，便于调试、序列化与比较。

export const T = {
  NUMBER: 'number',
  STRING: 'string',
  BOOLEAN: 'boolean',
  NULL: 'null',
  UNDEFINED: 'undefined',
  LIST: 'list',
  MAP: 'map',
  MATRIX: 'matrix',
  FUNCTION: 'function',
  CLASS: 'class',
  INSTANCE: 'instance'
};

export const num = (v) => ({ type: T.NUMBER, value: v });
export const str = (v) => ({ type: T.STRING, value: v });
export const bool = (v) => ({ type: T.BOOLEAN, value: v });
export const nul = () => ({ type: T.NULL, value: null });
export const undef = () => ({ type: T.UNDEFINED, value: undefined });
export const list = (v) => ({ type: T.LIST, value: v });
export const map = (v) => ({ type: T.MAP, value: v });          // value 是 Map
export const matrix = (rows) => ({ type: T.MATRIX, value: { rows } });
export const fn = (v) => ({ type: T.FUNCTION, value: v });
export const klass = (v) => ({ type: T.CLASS, value: v });
export const instance = (v) => ({ type: T.INSTANCE, value: v }); // value = { cls, fields: Map }

export function typeName(v) {
  if (!v || !v.type) return 'unknown';
  return v.type;
}

export function isNullish(v) {
  return !v || v.type === T.NULL || v.type === T.UNDEFINED;
}

// 真值语义：false / null / undefined / 0 / "" 为假，其余为真
export function isTruthy(v) {
  if (!v) return false;
  switch (v.type) {
    case T.BOOLEAN: return v.value === true;
    case T.NULL:
    case T.UNDEFINED: return false;
    case T.NUMBER: return v.value !== 0;
    case T.STRING: return v.value.length > 0;
    default: return true;
  }
}

export function toDisplay(v) {
  if (!v) return 'undefined';
  switch (v.type) {
    case T.STRING: return v.value;
    case T.NUMBER: return formatNumber(v.value);
    case T.BOOLEAN: return v.value ? 'true' : 'false';
    case T.NULL: return 'null';
    case T.UNDEFINED: return 'undefined';
    case T.LIST: return '[' + v.value.map(toDisplay).join(', ') + ']';
    case T.MAP: {
      const parts = [];
      for (const [k, val] of v.value) parts.push(String(k) + ': ' + toDisplay(val));
      return '{' + parts.join(', ') + '}';
    }
    case T.MATRIX: {
      const rows = v.value.rows.map((r) => '[' + r.map(toDisplay).join(', ') + ']');
      return '[' + rows.join(', ') + ']';
    }
    case T.FUNCTION: return '<fn ' + (v.value.name || 'anonymous') + '>';
    case T.CLASS: return '<class ' + v.value.name + '>';
    case T.INSTANCE: return '<' + v.value.cls.name + '>';
    default: return String(v.value);
  }
}

export function repr(v) {
  if (!v) return 'undefined';
  if (v.type === T.STRING) {
    return '"' + v.value.replace(/\\/g, '\\\\').replace(/"/g, '\\"') + '"';
  }
  return toDisplay(v);
}

export function formatNumber(n) {
  if (Number.isInteger(n)) return String(n);
  return String(Math.round(n * 1e12) / 1e12);
}

export function deepEqual(a, b) {
  if (a === b) return true;
  if (!a || !b) return false;
  if (a.type !== b.type) return false;
  switch (a.type) {
    case T.NUMBER:
    case T.STRING:
    case T.BOOLEAN:
      return a.value === b.value;
    case T.NULL:
    case T.UNDEFINED:
      return true;
    case T.LIST:
      if (a.value.length !== b.value.length) return false;
      for (let i = 0; i < a.value.length; i++) {
        if (!deepEqual(a.value[i], b.value[i])) return false;
      }
      return true;
    case T.MAP:
      if (a.value.size !== b.value.size) return false;
      for (const [k, v] of a.value) {
        if (!b.value.has(k)) return false;
        if (!deepEqual(v, b.value.get(k))) return false;
      }
      return true;
    case T.MATRIX:
      return deepEqual(list(a.value.rows), list(b.value.rows));
    default:
      return false;
  }
}

// 构造一个可被 catch 捕获的错误对象（带 message / name / line 字段）
export function makeError(message, name, line) {
  const fields = new Map();
  fields.set('message', str(message));
  fields.set('name', str(name || 'Error'));
  if (line != null) fields.set('line', num(line));
  return instance({ cls: { name: name || 'Error' }, fields });
}
