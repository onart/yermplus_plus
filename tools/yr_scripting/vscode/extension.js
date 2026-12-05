// Yrs VS Code 확장(spec-37 JId) — npm 의존 없이 VS Code API 만으로 언어 서버(yr_scripting --lsp)를 잇습니다.
// 서버는 표준 LSP 라 다른 편집기도 붙을 수 있고, 여기는 작은 JSON-RPC 클라이언트 + 공급자(진단·완성·정의로 가기·의미 토큰)입니다.
'use strict';

const vscode = require('vscode');
const childProcess = require('child_process');
const fs = require('fs');
const path = require('path');

const TOKEN_TYPES = ['namespace', 'type', 'class', 'enum', 'struct', 'parameter', 'variable', 'property', 'enumMember', 'function', 'method'];
const LEGEND = new vscode.SemanticTokensLegend(TOKEN_TYPES, []);
const SELECTOR = { language: 'yrs' };

let server = null;      // 자식 프로세스
let output = null;      // 출력 창
let diagnostics = null; // DiagnosticCollection
let nextId = 1;
const pending = new Map();
let buffer = Buffer.alloc(0);
let ready = null;       // initialize 가 끝나고 열린 글을 서버에 다 알리면 풀리는 Promise
let tokensChanged = null; // 의미 토큰 다시 묻기(EventEmitter) — 분석이 끝날 때(진단 게시) 울림

/// 서버 실행 파일: 설정 → 열린 파일에서 위로 build/tools/yr_scripting/bin → 확장을 묶은 빌드(server.json).
function findServer(startDir) {
  const exe = process.platform === 'win32' ? 'yr_scripting.exe' : 'yr_scripting';
  const configured = vscode.workspace.getConfiguration('yrs').get('serverPath');
  if (configured) { return configured; }
  for (let dir = startDir; dir; ) {
    const candidate = path.join(dir, 'build', 'tools', 'yr_scripting', 'bin', exe);
    if (fs.existsSync(candidate)) { return candidate; }
    const up = path.dirname(dir);
    if (up === dir) { break; }
    dir = up;
  }
  try {
    const baked = JSON.parse(fs.readFileSync(path.join(__dirname, 'server.json'), 'utf8'));
    if (baked.serverPath && fs.existsSync(baked.serverPath)) { return baked.serverPath; }
  } catch (e) { /* 묶을 때 적지 않음 */ }
  return null;
}

function send(message) {
  const body = Buffer.from(JSON.stringify(message), 'utf8');
  server.stdin.write('Content-Length: ' + body.length + '\r\n\r\n');
  server.stdin.write(body);
}

/// 글에 대한 물음: 서버가 그 글을 받은 뒤(ready)에 보냄 — 먼저 보내면 서버는 모르는 글이라 빈 답을 줌.
async function requestAfterOpen(method, params) {
  if (ready) { await ready; }
  return request(method, params);
}

function request(method, params) {
  if (!server) { return Promise.resolve(null); }
  const id = nextId++;
  return new Promise((resolve) => {
    pending.set(id, resolve);
    send({ jsonrpc: '2.0', id, method, params });
  });
}

function notify(method, params) {
  if (server) { send({ jsonrpc: '2.0', method, params }); }
}

/// 받은 바이트에서 Content-Length 틀을 잘라 처리.
function onData(chunk) {
  buffer = Buffer.concat([buffer, chunk]);
  for (;;) {
    const headerEnd = buffer.indexOf('\r\n\r\n');
    if (headerEnd < 0) { return; }
    const header = buffer.slice(0, headerEnd).toString('ascii');
    const match = /Content-Length:\s*(\d+)/i.exec(header);
    if (!match) {
      buffer = buffer.slice(headerEnd + 4);
      continue;
    }
    const length = Number(match[1]);
    if (buffer.length < headerEnd + 4 + length) { return; }
    const body = buffer.slice(headerEnd + 4, headerEnd + 4 + length).toString('utf8');
    buffer = buffer.slice(headerEnd + 4 + length);
    let message;
    try { message = JSON.parse(body); } catch (e) { continue; }
    if (message.id !== undefined && pending.has(message.id)) {
      const resolve = pending.get(message.id);
      pending.delete(message.id);
      resolve(message.error ? null : message.result);
    }
    else if (message.method === 'textDocument/publishDiagnostics') {
      const uri = vscode.Uri.parse(message.params.uri);
      diagnostics.set(uri, message.params.diagnostics.map((d) => {
        const r = d.range;
        const range = new vscode.Range(r.start.line, r.start.character, r.end.line, r.end.character);
        const item = new vscode.Diagnostic(range, d.message, d.severity === 2 ? vscode.DiagnosticSeverity.Warning : vscode.DiagnosticSeverity.Error);
        item.source = d.source;
        return item;
      }));
      // 분석이 끝났음 — 서버가 글을 받기 전에 물어 빈 답을 받은 색칠도 다시 묻게
      tokensChanged.fire();
    }
    else if (message.method === 'window/logMessage') {
      output.appendLine(message.params.message);
    }
  }
}

function start(startDir) {
  const exe = findServer(startDir);
  if (!exe) {
    vscode.window.showWarningMessage('Yrs: yr_scripting 실행 파일을 찾지 못했습니다 — 설정 yrs.serverPath 를 적어 주십시오.');
    return false;
  }
  const args = ['--lsp'];
  const stubDir = vscode.workspace.getConfiguration('yrs').get('stubDir');
  if (stubDir) { args.push('--stub-dir', stubDir); }
  output.appendLine('yrs: 서버 ' + exe + ' ' + args.join(' '));
  server = childProcess.spawn(exe, args, { stdio: ['pipe', 'pipe', 'pipe'] });
  server.stdout.on('data', onData);
  server.stderr.on('data', (d) => output.append(d.toString('utf8')));
  server.on('exit', (code) => {
    output.appendLine('yrs: 서버가 끝났습니다(' + code + ')');
    server = null;
    for (const resolve of pending.values()) { resolve(null); }
    pending.clear();
  });
  ready = request('initialize', { processId: process.pid, rootUri: null, capabilities: {} }).then(() => {
    notify('initialized', {});
    for (const doc of vscode.workspace.textDocuments) { open(doc); }
  });
  return true;
}

function open(doc) {
  if (doc.languageId !== 'yrs') { return; }
  notify('textDocument/didOpen', { textDocument: { uri: doc.uri.toString(), languageId: 'yrs', version: doc.version, text: doc.getText() } });
}

function activate(context) {
  output = vscode.window.createOutputChannel('Yrs');
  diagnostics = vscode.languages.createDiagnosticCollection('yrs');
  tokensChanged = new vscode.EventEmitter();
  context.subscriptions.push(output, diagnostics, tokensChanged);

  const ensure = (doc) => {
    if (doc.languageId !== 'yrs') { return; }
    if (!server && !start(path.dirname(doc.uri.fsPath))) { return; }
    if (ready) { ready.then(() => open(doc)); }
  };
  for (const doc of vscode.workspace.textDocuments) { ensure(doc); }

  context.subscriptions.push(
    vscode.workspace.onDidOpenTextDocument(ensure),
    vscode.workspace.onDidChangeTextDocument((e) => {
      if (e.document.languageId !== 'yrs') { return; }
      notify('textDocument/didChange', { textDocument: { uri: e.document.uri.toString(), version: e.document.version }, contentChanges: [{ text: e.document.getText() }] });
    }),
    vscode.workspace.onDidCloseTextDocument((doc) => {
      if (doc.languageId === 'yrs') { notify('textDocument/didClose', { textDocument: { uri: doc.uri.toString() } }); }
    }),
    vscode.workspace.onDidSaveTextDocument((doc) => {
      // 단위 C++ 헤더가 바뀌면 스텁을 다시 보게 .h 저장도 알림
      if (doc.languageId === 'yrs' || doc.fileName.endsWith('.h')) { notify('textDocument/didSave', { textDocument: { uri: doc.uri.toString() } }); }
    }),
    vscode.languages.registerCompletionItemProvider(SELECTOR, {
      async provideCompletionItems(doc, position) {
        const items = await requestAfterOpen('textDocument/completion', { textDocument: { uri: doc.uri.toString() }, position: { line: position.line, character: position.character } });
        if (!items) { return []; }
        return items.map((it) => {
          // LSP CompletionItemKind 는 1 부터, VS Code 는 0 부터
          const item = new vscode.CompletionItem(it.label, it.kind ? it.kind - 1 : vscode.CompletionItemKind.Text);
          if (it.detail) { item.detail = it.detail; }
          return item;
        });
      }
    }, '.', ':'),
    vscode.languages.registerDefinitionProvider(SELECTOR, {
      async provideDefinition(doc, position) {
        const loc = await requestAfterOpen('textDocument/definition', { textDocument: { uri: doc.uri.toString() }, position: { line: position.line, character: position.character } });
        if (!loc) { return null; }
        const r = loc.range;
        return new vscode.Location(vscode.Uri.parse(loc.uri), new vscode.Range(r.start.line, r.start.character, r.end.line, r.end.character));
      }
    }),
    vscode.languages.registerDocumentSemanticTokensProvider(SELECTOR, {
      onDidChangeSemanticTokens: tokensChanged.event,
      async provideDocumentSemanticTokens(doc) {
        const result = await requestAfterOpen('textDocument/semanticTokens/full', { textDocument: { uri: doc.uri.toString() } });
        return new vscode.SemanticTokens(Uint32Array.from(result && result.data ? result.data : []));
      }
    }, LEGEND)
  );
}

function deactivate() {
  if (!server) { return undefined; }
  return request('shutdown', null).then(() => notify('exit', null));
}

module.exports = { activate, deactivate };
