import * as vscode from "vscode";
import { Key, Line, check, find, format, keys, link, read } from "./projModel";

const selector: vscode.DocumentSelector = { pattern: "**/djinn.proj" };

function isManifest(document: vscode.TextDocument): boolean {
  return /(^|[\\/])djinn\.proj$/.test(document.fileName);
}

function explain(k: Key): vscode.MarkdownString {
  const text = new vscode.MarkdownString();
  text.appendMarkdown(`**${k.name}**\n\n`);
  text.appendText(k.about);
  if (k.kind === "boolean") {
    text.appendMarkdown("\n\nValues: `true`, `false`");
  } else if (k.values) {
    text.appendMarkdown(`\n\n${k.open ? "Usual values" : "Values"}: ${k.values.map((value) => `\`${value}\``).join(", ")}`);
  }
  text.appendMarkdown(`\n\n[Documentation](${link(k)})`);
  return text;
}

/** The section a key typed on 'position' would belong to: that of the closest key indented less than it. */
function sectionAt(lines: Line[], position: vscode.Position, indent: number): string {
  for (let i = position.line - 1; i >= 0; i--) {
    const line = lines[i];
    if (line.key && !line.list && line.indent < indent) {
      return keys.find((k) => k.name === line.key)?.kind === "section" ? line.key : line.section;
    }
  }
  return "";
}

function complete(document: vscode.TextDocument, position: vscode.Position): vscode.CompletionItem[] {
  const lines = read(document.getText());
  const before = document.lineAt(position.line).text.slice(0, position.character);
  const line = lines[position.line];
  const name = line.list || /^\s*([\w-]+):/.exec(before)?.[1];
  if (name) {
    const k = keys.find((found) => found.name === name);
    const values = k?.kind === "boolean" ? ["true", "false"] : k?.values || [];
    const quoted = /["'][^"']*$/.test(before);
    return values.map((value) => {
      const item = new vscode.CompletionItem(value, vscode.CompletionItemKind.EnumMember);
      // 'libs' and 'language-features' hold quoted names
      item.insertText = k!.kind === "list" && !quoted ? `'${value}'` : value;
      return item;
    });
  }
  const indent = before.length - before.trimStart().length;
  const section = sectionAt(lines, position, indent);
  const taken = new Set(lines.filter((l) => l.section === section && l.number !== position.line).map((l) => l.key));
  return keys
    .filter((k) => k.section === section && !taken.has(k.name))
    .map((k) => {
      const item = new vscode.CompletionItem(k.name, k.kind === "section" ? vscode.CompletionItemKind.Module : vscode.CompletionItemKind.Property);
      item.documentation = explain(k);
      const after = k.kind === "section" ? `:\n${" ".repeat(indent + 2)}` : k.kind === "list" ? ": [$0]" : ": $0";
      item.insertText = new vscode.SnippetString(k.name + after);
      if (k.kind !== "text" && k.kind !== "number") {
        item.command = { command: "editor.action.triggerSuggest", title: "Suggest" };
      }
      return item;
    });
}

/** Completion, hover, checks and formatting of djinn.proj. */
export function registerManifest(): vscode.Disposable[] {
  const problems = vscode.languages.createDiagnosticCollection("djinn.proj");
  const validate = (document: vscode.TextDocument): void => {
    if (!isManifest(document)) {
      return;
    }
    problems.set(
      document.uri,
      check(document.getText()).map((problem) => {
        const diagnostic = new vscode.Diagnostic(
          new vscode.Range(problem.line, problem.start, problem.line, problem.end),
          problem.message,
          problem.error ? vscode.DiagnosticSeverity.Error : vscode.DiagnosticSeverity.Warning
        );
        diagnostic.source = "djinn";
        return diagnostic;
      })
    );
  };
  vscode.workspace.textDocuments.forEach(validate);
  return [
    problems,
    vscode.workspace.onDidOpenTextDocument(validate),
    vscode.workspace.onDidChangeTextDocument((event) => validate(event.document)),
    vscode.workspace.onDidCloseTextDocument((document) => problems.delete(document.uri)),
    vscode.languages.registerCompletionItemProvider(selector, { provideCompletionItems: complete }, ":", "'", '"', "["),
    vscode.languages.registerHoverProvider(selector, {
      provideHover(document, position) {
        const line = read(document.getText())[position.line];
        const range = line.key ? new vscode.Range(position.line, line.indent, position.line, line.indent + line.key.length) : undefined;
        const known = line.key && line.section !== "android" ? find(line) : undefined;
        if (known && range && range.contains(position)) {
          return new vscode.Hover(explain(known), range);
        }
        // a value shows what its key says about it
        const owner = line.list ? keys.find((k) => k.name === line.list) : known;
        return owner && position.character >= line.valueStart ? new vscode.Hover(explain(owner)) : undefined;
      },
    }),
    vscode.languages.registerDocumentFormattingEditProvider(selector, {
      provideDocumentFormattingEdits(document) {
        const everything = document.validateRange(new vscode.Range(0, 0, document.lineCount, 0));
        const formatted = format(document.getText());
        return formatted === document.getText() ? [] : [vscode.TextEdit.replace(everything, formatted)];
      },
    }),
  ];
}
