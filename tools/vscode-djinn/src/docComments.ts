import * as vscode from "vscode";
import { ServerClient } from "./server";
import * as toolchain from "./toolchain";

interface DocTemplate {
  range: { start: { line: number; character: number }; end: { line: number; character: number } };
  snippet: string;
}

// Only these get a closing tag: a `>` after a generic such as `List<T>` is left alone.
const TAGS = new Set(
  "summary remarks returns value param paramref typeparam typeparamref exception see seealso example c code para list listheader item term description b i a inheritdoc".split(" ")
);

const OPENING_TAG = /<([A-Za-z]+)(\s[^<>]*)?>$/;

/** Writes the skeleton of a documentation comment after `///` and closes the XML tags typed inside one. */
export class DocComments {
  constructor(private readonly client: ServerClient) {}

  register(): vscode.Disposable {
    return vscode.workspace.onDidChangeTextDocument((event) => this.onChange(event));
  }

  private onChange(event: vscode.TextDocumentChangeEvent): void {
    const editor = vscode.window.activeTextEditor;
    if (!editor || editor.document !== event.document || event.document.languageId !== "djinn") {
      return;
    }
    if (event.reason !== undefined || event.contentChanges.length !== 1) {
      return;
    }
    const change = event.contentChanges[0];
    if (change.rangeLength !== 0 || (change.text !== "/" && change.text !== ">")) {
      return;
    }
    const position = change.range.start.translate(0, 1);
    const typed = event.document.lineAt(position.line).text.slice(0, position.character);
    if (change.text === "/") {
      if (/^\s*\/\/\/$/.test(typed) && toolchain.settings().get<boolean>("documentation.autoGenerate")) {
        void this.generate(editor, position);
      }
    } else if (toolchain.settings().get<boolean>("documentation.autoClosingTags")) {
      void this.close(editor, position, typed);
    }
  }

  private async generate(editor: vscode.TextEditor, position: vscode.Position): Promise<void> {
    const document = editor.document;
    const version = document.version;
    // the client sends the change to the server after the listeners have run
    await new Promise((resolve) => setTimeout(resolve, 0));
    const template = await this.client.request<DocTemplate | null>("djinn/docTemplate", {
      textDocument: { uri: document.uri.toString() },
      position: { line: position.line, character: position.character },
    });
    if (!template || document.version !== version || vscode.window.activeTextEditor !== editor) {
      return;
    }
    const { start, end } = template.range;
    const range = new vscode.Range(start.line, start.character, end.line, end.character);
    await vscode.commands.executeCommand("hideSuggestWidget");
    await editor.insertSnippet(new vscode.SnippetString(template.snippet), range);
  }

  private async close(editor: vscode.TextEditor, position: vscode.Position, typed: string): Promise<void> {
    if (!/^\s*\/\/\/(?!\/)/.test(typed) || typed.endsWith("/>")) {
      return;
    }
    const name = OPENING_TAG.exec(typed)?.[1];
    if (!name || name === "br" || !TAGS.has(name)) {
      return;
    }
    const rest = editor.document.lineAt(position.line).text.slice(position.character);
    if (rest.includes(`</${name}>`)) {
      return;
    }
    const version = editor.document.version;
    // inserting inside the change event would race with the editor placing the cursor
    await new Promise((resolve) => setTimeout(resolve, 0));
    if (editor.document.version !== version) {
      return;
    }
    await editor.insertSnippet(new vscode.SnippetString(`$0</${name}>`), position, { undoStopBefore: false, undoStopAfter: false });
  }
}
