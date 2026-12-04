// Opening a .djlib: the file is binary, so what is shown is the report of `djinnc --inspect-lib`.

import * as cp from "child_process";
import * as path from "path";
import * as vscode from "vscode";
import * as toolchain from "./toolchain";
import { ServerInfo } from "./types";

const VIEW = "djinn.djlib";

function escape(text: string): string {
  return text.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;");
}

function page(text: string): string {
  return `<!doctype html><html><head><meta charset="utf-8">
<meta http-equiv="Content-Security-Policy" content="default-src 'none'; style-src 'unsafe-inline'">
<style>pre { font-family: var(--vscode-editor-font-family); font-size: var(--vscode-editor-font-size); white-space: pre-wrap; }</style>
</head><body><pre>${escape(text)}</pre></body></html>`;
}

export class Libraries implements vscode.CustomReadonlyEditorProvider {
  constructor(private readonly getInfo: () => Promise<ServerInfo | undefined>) {}

  register(): vscode.Disposable[] {
    return [
      vscode.window.registerCustomEditorProvider(VIEW, this),
      vscode.commands.registerCommand("djinn.inspectLibrary", (uri?: vscode.Uri) => this.open(uri)),
    ];
  }

  openCustomDocument(uri: vscode.Uri): vscode.CustomDocument {
    return { uri, dispose: () => undefined };
  }

  async resolveCustomEditor(document: vscode.CustomDocument, panel: vscode.WebviewPanel): Promise<void> {
    const file = document.uri.fsPath;
    const refresh = async (): Promise<void> => {
      const report = await this.inspect(file);
      panel.webview.html = page(report);
    };
    const watcher = vscode.workspace.createFileSystemWatcher(new vscode.RelativePattern(vscode.Uri.file(path.dirname(file)), path.basename(file)));
    watcher.onDidChange(() => void refresh());
    watcher.onDidCreate(() => void refresh());
    panel.onDidDispose(() => watcher.dispose());
    panel.webview.html = page("Reading the library...");
    await refresh();
  }

  private async inspect(file: string): Promise<string> {
    const compiler = toolchain.compiler(await this.getInfo());
    if (!compiler) {
      return "djinnc was not found. Set djinn.compilerPath.";
    }
    return new Promise((resolve) => {
      const options = { env: toolchain.environment(), cwd: path.dirname(file), timeout: 30000, maxBuffer: 64 * 1024 * 1024 };
      cp.execFile(compiler, ["--inspect-lib", file], options, (error, stdout, stderr) => {
        const text = `${stdout}${stderr}`;
        resolve(error ? `${text}\ndjinnc could not inspect this file: ${error.message}` : text);
      });
    });
  }

  private async open(uri?: vscode.Uri): Promise<void> {
    const chosen = uri ?? (await vscode.window.showOpenDialog({ canSelectMany: false, filters: { "Djinn library": ["djlib"] } }))?.[0];
    if (chosen) {
      await vscode.commands.executeCommand("vscode.openWith", chosen, VIEW);
    }
  }
}
