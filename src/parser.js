// MatrixLang —— 语法分析器（递归下降）
//
// 产出 AST。语句以换行或分号分隔；表达式优先级自低到高：
//   赋值 = 管道 |> 逻辑或 or  空值合并 ??  逻辑与 and
//   相等 == !=  比较 < <= > >=  加减 + -  乘除模 * / %  一元 - ! not  后缀调用/下标/成员

import { ParseError } from './errors.js';
import { tokenize } from './lexer.js';

const ASSIGN_OPS = new Set(['=', '+=', '-=', '*=', '/=', '%=']);

export class Parser {
  constructor(tokens, filename) {
    this.tokens = tokens;
    this.pos = 0;
    this.filename = filename;
  }

  // ---- token 辅助 -------------------------------------------------

  peek(offset) {
    const i = this.pos + (offset || 0);
    return i < this.tokens.length ? this.tokens[i] : this.tokens[this.tokens.length - 1];
  }

  next() {
    const tok = this.tokens[this.pos];
    if (this.pos < this.tokens.length - 1) this.pos++;
    return tok;
  }

  check(type, value) {
    const tok = this.peek();
    return tok.type === type && (value === undefined || tok.value === value);
  }

  checkOp(op) {
    return this.check('operator', op);
  }

  checkKw(kw) {
    return this.check('keyword', kw);
  }

  matchOp(op) {
    if (this.checkOp(op)) { this.next(); return true; }
    return false;
  }

  matchKw(kw) {
    if (this.checkKw(kw)) { this.next(); return true; }
    return false;
  }

  expectOp(op) {
    if (!this.checkOp(op)) {
      const tok = this.peek();
      throw new ParseError('Expected "' + op + '" but found ' + describeToken(tok), tok.line);
    }
    return this.next();
  }

  expectKw(kw) {
    if (!this.checkKw(kw)) {
      const tok = this.peek();
      throw new ParseError('Expected "' + kw + '" but found ' + describeToken(tok), tok.line);
    }
    return this.next();
  }

  expect(type) {
    if (!this.check(type)) {
      const tok = this.peek();
      throw new ParseError('Expected ' + type + ' but found ' + describeToken(tok), tok.line);
    }
    return this.next();
  }

  expectIdent() {
    if (!this.check('identifier')) {
      const tok = this.peek();
      throw new ParseError('Expected an identifier but found ' + describeToken(tok), tok.line);
    }
    return this.next();
  }

  atEnd() {
    return this.peek().type === 'eof';
  }

  skipNewlines() {
    while (this.peek().type === 'newline') this.next();
  }

  isStatementEnd() {
    const tok = this.peek();
    if (tok.type === 'newline' || tok.type === 'eof') return true;
    if (tok.type === 'operator' && (tok.value === ';' || tok.value === '}')) return true;
    return false;
  }

  endStatement() {
    if (this.matchOp(';')) return;
    const tok = this.peek();
    if (tok.type === 'newline' || tok.type === 'eof') return;
    if (tok.type === 'operator' && tok.value === '}') return;
    throw new ParseError('Unexpected ' + describeToken(tok) + ' after statement', tok.line);
  }

  // ---- 程序与语句 -------------------------------------------------

  parseProgram() {
    const body = [];
    this.skipNewlines();
    while (!this.atEnd()) {
      body.push(this.parseStatement());
      this.skipNewlines();
    }
    return { type: 'Program', body, file: this.filename };
  }

  parseStatement() {
    const tok = this.peek();

    if (tok.type === 'keyword') {
      switch (tok.value) {
        case 'let':
        case 'const':
          return this.parseVarDecl();
        case 'fn':
          return this.parseFnDecl();
        case 'class':
          return this.parseClassDecl();
        case 'if':
          return this.parseIf();
        case 'while':
          return this.parseWhile();
        case 'for':
          return this.parseFor();
        case 'return': {
          this.next();
          const argument = this.isStatementEnd() ? null : this.parseExpression();
          this.endStatement();
          return { type: 'Return', argument, line: tok.line };
        }
        case 'break':
          this.next();
          this.endStatement();
          return { type: 'Break', line: tok.line };
        case 'continue':
          this.next();
          this.endStatement();
          return { type: 'Continue', line: tok.line };
        case 'throw': {
          this.next();
          const argument = this.parseExpression();
          this.endStatement();
          return { type: 'Throw', argument, line: tok.line };
        }
        case 'try':
          return this.parseTry();
        case 'import':
          return this.parseImport();
        case 'match': {
          const expr = this.parseMatchExpr();
          this.endStatement();
          return { type: 'ExprStatement', expression: expr, line: tok.line };
        }
        default:
          break;
      }
    }

    if (tok.type === 'operator' && tok.value === '{') {
      const block = this.parseBlock();
      return { type: 'BlockStatement', block, line: tok.line };
    }

    const expression = this.parseExpression();
    this.endStatement();
    return { type: 'ExprStatement', expression, line: tok.line };
  }

  parseVarDecl() {
    const kw = this.next(); // let / const
    const nameTok = this.expectIdent();
    let typeAnn = null;
    if (this.matchOp(':')) typeAnn = this.parseTypeAnnotation();
    let init = null;
    if (this.matchOp('=')) {
      this.skipNewlines();
      init = this.parseExpression();
    }
    this.endStatement();
    return {
      type: 'VarDecl', kind: kw.value, name: nameTok.value,
      typeAnn, init, line: kw.line
    };
  }

  parseFnDecl() {
    const kw = this.next(); // fn
    const nameTok = this.expectIdent();
    const params = this.parseParams();
    let retType = null;
    if (this.matchOp('->')) retType = this.parseTypeAnnotation();
    const body = this.parseBlock();
    return { type: 'FnDecl', name: nameTok.value, params, retType, body, line: kw.line };
  }

  parseParams() {
    this.expectOp('(');
    const params = [];
    this.skipNewlines();
    while (!this.checkOp(')')) {
      const nameTok = this.expectIdent();
      let typeAnn = null;
      if (this.matchOp(':')) typeAnn = this.parseTypeAnnotation();
      let def = null;
      if (this.matchOp('=')) {
        this.skipNewlines();
        def = this.parseExpression();
      }
      params.push({ name: nameTok.value, typeAnn, default: def });
      this.skipNewlines();
      if (!this.matchOp(',')) break;
      this.skipNewlines();
    }
    this.skipNewlines();
    this.expectOp(')');
    return params;
  }

  parseTypeAnnotation() {
    const tok = this.peek();
    if (tok.type === 'identifier') { this.next(); return tok.value; }
    if (tok.type === 'keyword' && (tok.value === 'fn' || tok.value === 'list' || tok.value === 'map')) {
      this.next();
      return tok.value;
    }
    throw new ParseError('Expected a type name but found ' + describeToken(tok), tok.line);
  }

  parseClassDecl() {
    const kw = this.next(); // class
    const nameTok = this.expectIdent();
    const body = this.parseClassBody();
    return { type: 'ClassDecl', name: nameTok.value, body, line: kw.line };
  }

  parseClassBody() {
    const open = this.expectOp('{');
    const fields = [];
    const methods = [];
    this.skipNewlines();
    while (!this.checkOp('}')) {
      if (this.atEnd()) throw new ParseError('Unexpected end of input in class body', open.line);
      if (this.checkKw('let') || this.checkKw('const')) {
        this.next();
        const nameTok = this.expectIdent();
        let typeAnn = null;
        if (this.matchOp(':')) typeAnn = this.parseTypeAnnotation();
        let init = null;
        if (this.matchOp('=')) {
          this.skipNewlines();
          init = this.parseExpression();
        }
        fields.push({ name: nameTok.value, typeAnn, init });
      } else if (this.checkKw('fn')) {
        this.next();
        const nameTok = this.expectIdent();
        const params = this.parseParams();
        let retType = null;
        if (this.matchOp('->')) retType = this.parseTypeAnnotation();
        const body = this.parseBlock();
        methods.push({ name: nameTok.value, params, retType, body });
      } else {
        const tok = this.peek();
        throw new ParseError('Unexpected ' + describeToken(tok) + ' in class body', tok.line);
      }
      this.skipNewlines();
    }
    this.next(); // }
    return { fields, methods, line: open.line };
  }

  parseBlock() {
    const open = this.expectOp('{');
    const body = [];
    this.skipNewlines();
    while (!this.checkOp('}')) {
      if (this.atEnd()) throw new ParseError('Unexpected end of input, expected "}"', open.line);
      body.push(this.parseStatement());
      this.skipNewlines();
    }
    this.next(); // }
    return { type: 'Block', body, line: open.line };
  }

  parseIf() {
    const kw = this.next(); // if
    this.expectOp('(');
    this.skipNewlines();
    const test = this.parseExpression();
    this.skipNewlines();
    this.expectOp(')');
    const consequent = this.parseBlock();
    this.skipNewlines();
    let alternate = null;
    if (this.checkKw('else')) {
      this.next();
      this.skipNewlines();
      if (this.checkKw('if')) alternate = this.parseIf();
      else alternate = this.parseBlock();
    }
    return { type: 'If', test, consequent, alternate, line: kw.line };
  }

  parseWhile() {
    const kw = this.next(); // while
    this.expectOp('(');
    this.skipNewlines();
    const test = this.parseExpression();
    this.skipNewlines();
    this.expectOp(')');
    const body = this.parseBlock();
    return { type: 'While', test, body, line: kw.line };
  }

  parseFor() {
    const kw = this.next(); // for
    let target;
    if (this.checkOp('[')) target = this.parseListPattern();
    else {
      const nameTok = this.expectIdent();
      target = { type: 'IdentPattern', name: nameTok.value, line: nameTok.line };
    }
    this.expectKw('in');
    this.skipNewlines();
    const iterable = this.parseExpression();
    const body = this.parseBlock();
    return { type: 'For', target, iterable, body, line: kw.line };
  }

  parseTry() {
    const kw = this.next(); // try
    const block = this.parseBlock();
    this.skipNewlines();
    let param = null;
    let handler = null;
    let finalizer = null;
    if (this.checkKw('catch')) {
      this.next();
      this.skipNewlines();
      if (this.matchOp('(')) {
        param = this.expectIdent().value;
        this.expectOp(')');
      }
      handler = this.parseBlock();
      this.skipNewlines();
    }
    if (this.checkKw('finally')) {
      this.next();
      finalizer = this.parseBlock();
    }
    return { type: 'Try', block, param, handler, finalizer, line: kw.line };
  }

  parseImport() {
    const kw = this.next(); // import
    const src = this.expect('string');
    let alias = null;
    if (this.check('identifier') && this.peek().value === 'as') {
      this.next();
      alias = this.expectIdent().value;
    }
    this.endStatement();
    return { type: 'Import', source: src.value, alias, line: kw.line };
  }

  // ---- 表达式 -----------------------------------------------------

  parseExpression() {
    return this.parseAssignment();
  }

  parseAssignment() {
    const left = this.parsePipe();
    const tok = this.peek();
    if (tok.type === 'operator' && ASSIGN_OPS.has(tok.value)) {
      this.next();
      this.skipNewlines();
      const right = this.parseAssignment();
      this.assertAssignable(left);
      return { type: 'Assign', target: left, operator: tok.value, value: right, line: tok.line };
    }
    return left;
  }

  assertAssignable(node) {
    const ok = node.type === 'Ident' || node.type === 'Index' || node.type === 'Member';
    if (!ok) {
      throw new ParseError('Invalid assignment target', node.line);
    }
  }

  parsePipe() {
    let left = this.parseOr();
    while (this.checkOp('|>')) {
      const opTok = this.next();
      this.skipNewlines();
      const right = this.parsePostfix();
      left = { type: 'Pipe', left, right, line: opTok.line };
    }
    return left;
  }

  parseOr() {
    let left = this.parseNullish();
    while (this.checkKw('or') || this.checkOp('||')) {
      const opTok = this.next();
      this.skipNewlines();
      const right = this.parseNullish();
      left = { type: 'Logical', op: 'or', left, right, line: opTok.line };
    }
    return left;
  }

  parseNullish() {
    let left = this.parseAnd();
    while (this.checkOp('??')) {
      const opTok = this.next();
      this.skipNewlines();
      const right = this.parseAnd();
      left = { type: 'Nullish', left, right, line: opTok.line };
    }
    return left;
  }

  parseAnd() {
    let left = this.parseEquality();
    while (this.checkKw('and') || this.checkOp('&&')) {
      const opTok = this.next();
      this.skipNewlines();
      const right = this.parseEquality();
      left = { type: 'Logical', op: 'and', left, right, line: opTok.line };
    }
    return left;
  }

  parseEquality() {
    let left = this.parseComparison();
    while (this.checkOp('==') || this.checkOp('!=')) {
      const opTok = this.next();
      this.skipNewlines();
      const right = this.parseComparison();
      left = { type: 'Binary', op: opTok.value, left, right, line: opTok.line };
    }
    return left;
  }

  parseComparison() {
    let left = this.parseAdditive();
    while (this.checkOp('<') || this.checkOp('<=') || this.checkOp('>') || this.checkOp('>=')) {
      const opTok = this.next();
      this.skipNewlines();
      const right = this.parseAdditive();
      left = { type: 'Binary', op: opTok.value, left, right, line: opTok.line };
    }
    return left;
  }

  parseAdditive() {
    let left = this.parseMultiplicative();
    while (this.checkOp('+') || this.checkOp('-')) {
      const opTok = this.next();
      this.skipNewlines();
      const right = this.parseMultiplicative();
      left = { type: 'Binary', op: opTok.value, left, right, line: opTok.line };
    }
    return left;
  }

  parseMultiplicative() {
    let left = this.parseUnary();
    while (this.checkOp('*') || this.checkOp('/') || this.checkOp('%')) {
      const opTok = this.next();
      this.skipNewlines();
      const right = this.parseUnary();
      left = { type: 'Binary', op: opTok.value, left, right, line: opTok.line };
    }
    return left;
  }

  parseUnary() {
    const tok = this.peek();
    if (tok.type === 'operator' && (tok.value === '-' || tok.value === '!')) {
      this.next();
      const argument = this.parseUnary();
      return { type: 'Unary', op: tok.value, argument, line: tok.line };
    }
    if (tok.type === 'keyword' && tok.value === 'not') {
      this.next();
      const argument = this.parseUnary();
      return { type: 'Unary', op: '!', argument, line: tok.line };
    }
    return this.parsePostfix();
  }

  parsePostfix() {
    let expr = this.parsePrimary();
    for (;;) {
      const tok = this.peek();
      if (tok.type === 'operator' && tok.value === '(') {
        const args = this.parseArgs();
        expr = { type: 'Call', callee: expr, args, line: tok.line };
        continue;
      }
      if (tok.type === 'operator' && tok.value === '[') {
        this.next();
        this.skipNewlines();
        const index = this.parseExpression();
        this.skipNewlines();
        this.expectOp(']');
        expr = { type: 'Index', object: expr, index, line: tok.line };
        continue;
      }
      if (tok.type === 'operator' && (tok.value === '.' || tok.value === '?.')) {
        this.next();
        this.skipNewlines();
        const nameTok = this.expectIdent();
        expr = {
          type: 'Member', object: expr, name: nameTok.value,
          optional: tok.value === '?.', line: tok.line
        };
        continue;
      }
      break;
    }
    return expr;
  }

  parseArgs() {
    this.expectOp('(');
    const args = [];
    this.skipNewlines();
    while (!this.checkOp(')')) {
      if (this.check('identifier') && this.peek(1).type === 'operator' && this.peek(1).value === ':') {
        const nameTok = this.next();
        this.next(); // ':'
        this.skipNewlines();
        args.push({ name: nameTok.value, value: this.parseExpression() });
      } else {
        args.push({ name: null, value: this.parseExpression() });
      }
      this.skipNewlines();
      if (!this.matchOp(',')) break;
      this.skipNewlines();
    }
    this.skipNewlines();
    this.expectOp(')');
    return args;
  }

  parsePrimary() {
    const tok = this.peek();

    if (tok.type === 'number') {
      this.next();
      return { type: 'Num', value: tok.value, line: tok.line };
    }
    if (tok.type === 'string') {
      this.next();
      return { type: 'Str', value: tok.value, line: tok.line };
    }
    if (tok.type === 'template') {
      this.next();
      return { type: 'Template', parts: tok.value, line: tok.line };
    }
    if (tok.type === 'identifier') {
      this.next();
      return { type: 'Ident', name: tok.value, line: tok.line };
    }

    if (tok.type === 'keyword') {
      switch (tok.value) {
        case 'true':
          this.next();
          return { type: 'Bool', value: true, line: tok.line };
        case 'false':
          this.next();
          return { type: 'Bool', value: false, line: tok.line };
        case 'null':
          this.next();
          return { type: 'Null', line: tok.line };
        case 'this':
          this.next();
          return { type: 'This', line: tok.line };
        case 'new': {
          this.next();
          const cls = this.expectIdent();
          const args = this.parseArgs();
          return { type: 'New', callee: cls.value, args, line: tok.line };
        }
        case 'match':
          return this.parseMatchExpr();
        case 'fn': {
          this.next();
          const params = this.parseParams();
          let retType = null;
          if (this.matchOp('->')) retType = this.parseTypeAnnotation();
          const body = this.parseBlock();
          return { type: 'Lambda', params, retType, body, isBlock: true, line: tok.line };
        }
        default:
          break;
      }
    }

    if (tok.type === 'operator') {
      if (tok.value === '(') {
        this.next();
        this.skipNewlines();
        const expression = this.parseExpression();
        this.skipNewlines();
        this.expectOp(')');
        return { type: 'Group', expression, line: tok.line };
      }
      if (tok.value === '[') return this.parseListLiteral();
      if (tok.value === '{') return this.parseMapLiteral();
      if (tok.value === '|') return this.parseLambda();
    }

    throw new ParseError('Unexpected ' + describeToken(tok), tok.line);
  }

  parseListLiteral() {
    const open = this.expectOp('[');
    const items = [];
    this.skipNewlines();
    while (!this.checkOp(']')) {
      items.push(this.parseExpression());
      this.skipNewlines();
      if (!this.matchOp(',')) break;
      this.skipNewlines();
    }
    this.skipNewlines();
    this.expectOp(']');
    return { type: 'ListLiteral', items, line: open.line };
  }

  parseMapLiteral() {
    const open = this.expectOp('{');
    const entries = [];
    this.skipNewlines();
    while (!this.checkOp('}')) {
      const keyTok = this.peek();
      let key;
      if (keyTok.type === 'identifier') { this.next(); key = keyTok.value; }
      else if (keyTok.type === 'string') { this.next(); key = keyTok.value; }
      else if (keyTok.type === 'number') { this.next(); key = String(keyTok.value); }
      else throw new ParseError('Invalid map key ' + describeToken(keyTok), keyTok.line);
      this.expectOp(':');
      this.skipNewlines();
      entries.push({ key, value: this.parseExpression() });
      this.skipNewlines();
      if (!this.matchOp(',')) break;
      this.skipNewlines();
    }
    this.skipNewlines();
    this.expectOp('}');
    return { type: 'MapLiteral', entries, line: open.line };
  }

  parseLambda() {
    const open = this.next(); // '|'
    const params = [];
    this.skipNewlines();
    while (!this.checkOp('|')) {
      const nameTok = this.expectIdent();
      let typeAnn = null;
      if (this.matchOp(':')) typeAnn = this.parseTypeAnnotation();
      params.push({ name: nameTok.value, typeAnn, default: null });
      this.skipNewlines();
      if (!this.matchOp(',')) break;
      this.skipNewlines();
    }
    this.expectOp('|');
    this.skipNewlines();
    let body;
    let isBlock = false;
    if (this.checkOp('{')) {
      body = this.parseBlock();
      isBlock = true;
    } else {
      body = this.parseExpression();
    }
    return { type: 'Lambda', params, retType: null, body, isBlock, line: open.line };
  }

  parseMatchExpr() {
    const kw = this.next(); // match
    const subject = this.parseExpression();
    this.skipNewlines();
    this.expectOp('{');
    const cases = [];
    this.skipNewlines();
    while (!this.checkOp('}')) {
      if (this.atEnd()) throw new ParseError('Unexpected end of input in match block', kw.line);
      const pattern = this.parsePattern();
      this.skipNewlines();
      this.expectOp('=>');
      this.skipNewlines();
      let body;
      let isBlock = false;
      if (this.checkOp('{')) {
        body = this.parseBlock();
        isBlock = true;
      } else {
        body = this.parseExpression();
      }
      cases.push({ pattern, body, isBlock });
      this.skipNewlines();
      this.matchOp(',');
      this.skipNewlines();
    }
    this.expectOp('}');
    return { type: 'Match', subject, cases, line: kw.line };
  }

  // ---- 模式 -------------------------------------------------------

  parsePattern() {
    let pattern = this.parsePrimaryPattern();
    while (this.checkOp('|')) {
      const opTok = this.next();
      this.skipNewlines();
      const alternative = this.parsePrimaryPattern();
      pattern = { type: 'AltPattern', alternatives: [pattern, alternative], line: opTok.line };
    }
    return pattern;
  }

  parsePrimaryPattern() {
    const tok = this.peek();

    if (tok.type === 'identifier') {
      this.next();
      if (tok.value === '_') return { type: 'Wildcard', line: tok.line };
      if (tok.value[0] >= 'A' && tok.value[0] <= 'Z') {
        if (this.checkOp('(')) {
          const fields = this.parsePatternArgs();
          return { type: 'ClassPattern', name: tok.value, fields, line: tok.line };
        }
        return { type: 'ClassPattern', name: tok.value, fields: null, line: tok.line };
      }
      return { type: 'IdentPattern', name: tok.value, line: tok.line };
    }

    if (tok.type === 'number') {
      this.next();
      return { type: 'LiteralPattern', value: { type: 'number', value: tok.value }, line: tok.line };
    }
    if (tok.type === 'string') {
      this.next();
      return { type: 'LiteralPattern', value: { type: 'string', value: tok.value }, line: tok.line };
    }
    if (tok.type === 'keyword') {
      if (tok.value === 'true' || tok.value === 'false') {
        this.next();
        return {
          type: 'LiteralPattern',
          value: { type: 'boolean', value: tok.value === 'true' },
          line: tok.line
        };
      }
      if (tok.value === 'null') {
        this.next();
        return { type: 'LiteralPattern', value: { type: 'null', value: null }, line: tok.line };
      }
    }
    if (tok.type === 'operator' && tok.value === '[') return this.parseListPattern();
    if (tok.type === 'operator' && tok.value === '{') return this.parseMapPattern();

    throw new ParseError('Invalid pattern ' + describeToken(tok), tok.line);
  }

  parsePatternArgs() {
    this.expectOp('(');
    const args = [];
    this.skipNewlines();
    while (!this.checkOp(')')) {
      args.push(this.parsePattern());
      this.skipNewlines();
      if (!this.matchOp(',')) break;
      this.skipNewlines();
    }
    this.skipNewlines();
    this.expectOp(')');
    return args;
  }

  parseListPattern() {
    const open = this.expectOp('[');
    const items = [];
    this.skipNewlines();
    while (!this.checkOp(']')) {
      items.push(this.parsePattern());
      this.skipNewlines();
      if (!this.matchOp(',')) break;
      this.skipNewlines();
    }
    this.skipNewlines();
    this.expectOp(']');
    return { type: 'ListPattern', items, line: open.line };
  }

  parseMapPattern() {
    const open = this.expectOp('{');
    const entries = [];
    this.skipNewlines();
    while (!this.checkOp('}')) {
      const keyTok = this.peek();
      let key;
      if (keyTok.type === 'identifier') { this.next(); key = keyTok.value; }
      else if (keyTok.type === 'string') { this.next(); key = keyTok.value; }
      else throw new ParseError('Invalid map pattern key ' + describeToken(keyTok), keyTok.line);
      this.expectOp(':');
      this.skipNewlines();
      entries.push({ key, pattern: this.parsePattern() });
      this.skipNewlines();
      if (!this.matchOp(',')) break;
      this.skipNewlines();
    }
    this.skipNewlines();
    this.expectOp('}');
    return { type: 'MapPattern', entries, line: open.line };
  }
}

export function parse(source, filename) {
  const tokens = tokenize(source, filename);
  return new Parser(tokens, filename).parseProgram();
}

export function describeToken(tok) {
  if (!tok) return 'end of input';
  switch (tok.type) {
    case 'eof': return 'end of input';
    case 'newline': return 'end of line';
    case 'identifier': return 'identifier "' + tok.value + '"';
    case 'keyword': return 'keyword "' + tok.value + '"';
    case 'number': return 'number ' + tok.value;
    case 'string': return 'string literal';
    case 'template': return 'template literal';
    default: return 'operator "' + tok.value + '"';
  }
}
