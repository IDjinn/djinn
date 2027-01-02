import * as vscode from "vscode";

const docs = "https://djinn-docs.vercel.app/docs/basics/functions";
const about = "A method whose return type is 'this' gives its receiver back, so calls can be chained. This 'return this;' is added by the compiler: it is not written in the file.";

interface Found {
  position: vscode.Position;
  label: string;
  spaceBefore: boolean;
  spaceAfter: boolean;
}

/**
 * Draws the hints of the language server. The editor's own inlay hints take their color from the theme, which can make
 * them look like code, and can never take a line of their own: here they have the 'djinn.hintForeground' color, and the
 * 'return this;' of a method written over several lines is a code lens on the line above its '}'.
 */
export class Hints implements vscode.CodeLensProvider, vscode.Disposable {
  private readonly found = new Map<string, Found[]>();
  private readonly changed = new vscode.EventEmitter<void>();
  readonly onDidChangeCodeLenses = this.changed.event;

  private readonly decoration = vscode.window.createTextEditorDecorationType({});
  private readonly subscriptions: vscode.Disposable[];

  constructor() {
    this.subscriptions = [
      vscode.languages.registerCodeLensProvider({ language: "djinn" }, this),
      vscode.window.onDidChangeVisibleTextEditors(() => this.draw()),
      vscode.workspace.onDidCloseTextDocument((document) => this.found.delete(document.uri.toString())),
      vscode.workspace.onDidChangeConfiguration((event) => {
        if (event.affectsConfiguration("editor.inlayHints") || event.affectsConfiguration("editor.codeLens")) {
          this.refresh();
        }
      }),
    ];
  }

  /** The middleware of the language client: asks for the hints of the whole file and hands the editor none. */
  async provide(
    document: vscode.TextDocument,
    token: vscode.CancellationToken,
    next: (range: vscode.Range) => vscode.ProviderResult<vscode.InlayHint[]>
  ): Promise<vscode.InlayHint[]> {
    const everything = document.validateRange(new vscode.Range(0, 0, document.lineCount, 0));
    const hints = await next(everything);
    if (hints && !token.isCancellationRequested) {
      this.found.set(
        document.uri.toString(),
        hints.map((hint) => ({
          position: hint.position,
          label: typeof hint.label === "string" ? hint.label : hint.label.map((part) => part.value).join(""),
          spaceBefore: hint.paddingLeft === true,
          spaceAfter: hint.paddingRight === true,
        }))
      );
      this.refresh();
    }
    return [];
  }

  clear(): void {
    this.found.clear();
    this.refresh();
  }

  provideCodeLenses(document: vscode.TextDocument): vscode.CodeLens[] {
    const lenses: vscode.CodeLens[] = [];
    for (const hint of this.shown(document)) {
      const line = this.ownLine(document, hint);
      if (line === undefined) {
        continue;
      }
      // a code lens starts where its line does: step in to where the body of the method is written
      const options = vscode.window.visibleTextEditors.find((editor) => editor.document === document)?.options;
      const step = typeof options?.tabSize === "number" ? options.tabSize : 4;
      // the editor trims the title: the zero-width space keeps the indentation
      lenses.push(
        new vscode.CodeLens(new vscode.Range(line, 0, line, 0), {
          title: "\u200b" + "\u00a0".repeat(step) + hint.label,
          tooltip: about + "\n\nClick to open the documentation.",
          command: "vscode.open",
          arguments: [vscode.Uri.parse(docs)],
        })
      );
    }
    return lenses;
  }

  dispose(): void {
    this.subscriptions.forEach((subscription) => subscription.dispose());
    this.decoration.dispose();
    this.changed.dispose();
  }

  private refresh(): void {
    this.draw();
    this.changed.fire();
  }

  private shown(document: vscode.TextDocument): Found[] {
    const enabled = vscode.workspace.getConfiguration("editor", document).get<string>("inlayHints.enabled");
    return enabled === "off" ? [] : this.found.get(document.uri.toString()) || [];
  }

  /** The line of the '}' a 'return this;' goes above; undefined for a hint that stays beside the code. */
  private ownLine(document: vscode.TextDocument, hint: Found): number | undefined {
    if (hint.label !== "return this;" || !vscode.workspace.getConfiguration("editor", document).get<boolean>("codeLens", true)) {
      return undefined;
    }
    const rest = document.getText(new vscode.Range(hint.position, document.positionAt(document.getText().length)));
    const blank = /^(\s|\/\/[^\n]*|\/\*[\s\S]*?\*\/)*/.exec(rest)![0];
    if (rest[blank.length] !== "}") {
      return undefined;
    }
    const brace = document.positionAt(document.offsetAt(hint.position) + blank.length);
    return brace.line > hint.position.line ? brace.line : undefined;
  }

  private draw(): void {
    for (const editor of vscode.window.visibleTextEditors) {
      if (editor.document.languageId !== "djinn") {
        continue;
      }
      const options = this.shown(editor.document)
        .filter((hint) => this.ownLine(editor.document, hint) === undefined)
        .map((hint) => ({
          // the hint has no text of its own to point at: the character after it shows what it is
          range: new vscode.Range(hint.position, hint.position.translate(0, hint.label === "return this;" ? 1 : 0)),
          hoverMessage: hint.label === "return this;" ? `${about}\n\n[Documentation](${docs})` : undefined,
          renderOptions: {
            before: {
              contentText: (hint.spaceBefore ? "\u00a0" : "") + hint.label + (hint.spaceAfter ? "\u00a0" : ""),
              color: new vscode.ThemeColor("djinn.hintForeground"),
              fontStyle: "italic",
            },
          },
        }));
      editor.setDecorations(this.decoration, options);
    }
  }
}
