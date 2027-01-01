import * as vscode from "vscode";

const ATTRIBUTE = /[\[,]\s*Issue\s*\(((?:\s*(?:\w+\s*[:=]\s*)?(?:"(?:\\.|[^"\\\n])*"|[^,()"\]\n]+)\s*,?)*)\)/g;
const ARGUMENT = /(?:(\w+)\s*[:=]\s*)?(?:"((?:\\.|[^"\\\n])*)"|([^,"\s]+))/g;
const GITHUB = /^https:\/\/github\.com\/([\w.-]+)\/([\w.-]+)\/(?:issues|pull)\/(\d+)(?:[/?#].*)?$/;
const FIELDS = ["id", "description", "url"];
const KEEP_MS = 5 * 60 * 1000;

type State = "open" | "closed" | "merged" | "draft";

const ICONS: Record<State, string> = { open: "○ open", closed: "● closed", merged: "✔ merged", draft: "◌ draft" };

interface Issue {
  range: vscode.Range;
  id: string;
  description: string;
  url: string;
}

function parse(document: vscode.TextDocument): Issue[] {
  const found: Issue[] = [];
  for (const match of document.getText().matchAll(ATTRIBUTE)) {
    const fields: Record<string, string> = {};
    let position = 0;
    for (const argument of match[1].matchAll(ARGUMENT)) {
      const name = argument[1] ?? FIELDS[position];
      position++;
      if (name) {
        fields[name] = argument[2]?.replace(/\\(.)/g, "$1") ?? argument[3];
      }
    }
    if (!fields.id) {
      continue;
    }
    const start = (match.index ?? 0) + 1;
    const range = new vscode.Range(document.positionAt(start), document.positionAt((match.index ?? 0) + match[0].length));
    found.push({ range, id: fields.id, description: fields.description ?? "", url: fields.url ?? "" });
  }
  return found;
}

/** Shows the issue of each [Issue(...)] on hover and, when asked to, its state on GitHub after it. */
export class Issues {
  private readonly decoration = vscode.window.createTextEditorDecorationType({});
  private readonly states = new Map<string, { at: number; state: Promise<State | undefined> }>();
  private timer: NodeJS.Timeout | undefined;

  register(): vscode.Disposable[] {
    const later = (): void => {
      clearTimeout(this.timer);
      this.timer = setTimeout(() => this.renderAll(), 300);
    };
    this.renderAll();
    return [
      this.decoration,
      vscode.window.onDidChangeVisibleTextEditors(later),
      vscode.workspace.onDidChangeTextDocument(later),
      vscode.workspace.onDidChangeConfiguration((event) => {
        if (event.affectsConfiguration("djinn.issues")) {
          later();
        }
      }),
      { dispose: () => clearTimeout(this.timer) },
    ];
  }

  private renderAll(): void {
    for (const editor of vscode.window.visibleTextEditors) {
      if (editor.document.languageId === "djinn") {
        void this.render(editor);
      }
    }
  }

  private async render(editor: vscode.TextEditor): Promise<void> {
    const version = editor.document.version;
    const ask = vscode.workspace.getConfiguration("djinn").get<boolean>("issues.showState", false);
    const options = await Promise.all(
      parse(editor.document).map(async (issue): Promise<vscode.DecorationOptions> => {
        const state = ask ? await this.state(issue.url) : undefined;
        const text = new vscode.MarkdownString();
        text.appendMarkdown("**Issue** ");
        text.appendText(issue.id + (state ? `: ${state}` : ""));
        if (issue.description) {
          text.appendMarkdown("\n\n");
          text.appendText(issue.description);
        }
        if (/^https?:\/\/[^\s()<>]+$/.test(issue.url)) {
          text.appendMarkdown(`\n\n<${issue.url}>`);
        }
        const after = state ? { contentText: ` ${ICONS[state]}`, color: new vscode.ThemeColor("editorCodeLens.foreground") } : undefined;
        return { range: issue.range, hoverMessage: text, renderOptions: { after } };
      })
    );
    if (editor.document.version === version) {
      editor.setDecorations(this.decoration, options);
    }
  }

  private state(url: string): Promise<State | undefined> {
    const match = GITHUB.exec(url);
    if (!match) {
      return Promise.resolve(undefined);
    }
    const known = this.states.get(url);
    if (known && Date.now() - known.at < KEEP_MS) {
      return known.state;
    }
    const state = this.ask(match[1], match[2], match[3]);
    this.states.set(url, { at: Date.now(), state });
    return state;
  }

  // The issues endpoint answers for pull requests too. Without a sign-in GitHub allows 60 requests an hour.
  private async ask(owner: string, repository: string, number: string): Promise<State | undefined> {
    try {
      const answer = await fetch(`https://api.github.com/repos/${owner}/${repository}/issues/${number}`, {
        headers: { accept: "application/vnd.github+json", "user-agent": "djinn-vscode" },
      });
      if (!answer.ok) {
        return undefined;
      }
      const issue = (await answer.json()) as { state: string; draft?: boolean; pull_request?: { merged_at: string | null } };
      if (issue.pull_request?.merged_at) {
        return "merged";
      }
      if (issue.state !== "open") {
        return "closed";
      }
      return issue.draft ? "draft" : "open";
    } catch {
      return undefined;
    }
  }
}
