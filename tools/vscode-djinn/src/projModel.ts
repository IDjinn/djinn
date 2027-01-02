// What a djinn.proj may say, and the rules the editor applies to it. djinnc reads the file line by line
// (djinnc/src/driver/project.djinn, keys in project_keys.djinn): this keeps to the same reading. No editor API here.

const site = "https://djinn-docs.vercel.app/docs/";

export type Section = "" | "compiler" | "output" | "generator" | "logger" | "android";

export interface Key {
  name: string;
  section: Section;
  about: string;
  /** Path of the documentation page, under the site. */
  page: string;
  kind: "text" | "number" | "boolean" | "word" | "list" | "section";
  /** The accepted values of a 'word'; the usual items of a 'list'. */
  values?: string[];
  /** Whether other values are accepted too. */
  open?: boolean;
}

const platforms = ["windows", "linux", "macos", "android", "ios", "web", "desktop", "mobile", "native"];
const features = [
  "namespace-externs",
  "lifetimes",
  "non-null-pointers",
  "dynamic-access",
  "mutable-this",
  "delete-statement",
  "exclusive-pointers",
  "owned-new",
];
const flags = "advanced/compiler-flags";

function key(section: Section, name: string, kind: Key["kind"], page: string, about: string, values?: string[], open?: boolean): Key {
  return { section, name, kind, page, about, values, open };
}

export const keys: Key[] = [
  key("", "project", "text", "tooling/compiler", "The name of the project."),
  key("", "version", "text", "tooling/compiler", "The version of the project."),
  key("", "compiler", "section", "tooling/compiler", "What djinnc builds and how."),
  key("", "android", "section", "tooling/compiler", "Metadata of the Android application, read by the packaging tools."),

  key("compiler", "language", "text", "advanced/language-versions", "The language version of the sources, 'major.minor'. Without it the sources are in 0.7."),
  key("compiler", "language-features", "list", "advanced/language-versions", "Single language features turned on without moving the version.", features),
  key("compiler", "output", "section", "tooling/compiler", "What comes out of the build and where."),
  key("compiler", "entry", "text", "tooling/compiler", "The source file with 'main'."),
  key("compiler", "sources", "list", "tooling/compiler", "More source files or folders of the project, relative to it."),
  key("compiler", "libs", "list", "advanced/libraries", "The libraries the project imports. With this key the std is linked only when it is listed.", ["std", "testing", "ui", "ui_macros", "spirv", "vulkan", "android"], true),
  key("compiler", "test-libs", "list", "tooling/testing", "Libraries that only 'djinnc test' links.", ["std", "testing"], true),
  key("compiler", "test-excludes", "list", "tooling/testing", "Sources left out of a test build."),
  key("compiler", "native-libs", "list", "tooling/compiler", "Arguments for the linker, such as '-L<folder>' and '-l<name>', each between quotes."),
  key("compiler", "targets", "list", "advanced/compiler-flags", "The platforms the project supports.", platforms, true),
  key("compiler", "library-mode", "boolean", "advanced/libraries", "The older way of saying 'type: \"library\"'."),
  key("compiler", "overflow", "word", flags, "Whether integer arithmetic wraps or is checked.", ["wrap", "checked"]),
  key("compiler", "warn-overflow", "boolean", flags, "Warn about arithmetic that may overflow."),
  key("compiler", "contracts", "word", "advanced/contracts", "What a broken contract does.", ["check", "observe", "ignore"]),
  key("compiler", "optimization", "word", flags, "The optimization level.", ["O0", "O1", "O2", "O3", "Os", "Oz"]),
  key("compiler", "cpu", "text", flags, "The processor to generate code for."),
  key("compiler", "features", "text", flags, "Processor features to turn on or off."),
  key("compiler", "range-opt", "boolean", "compiler/llvm-passes", "'false' turns the optimizations of value ranges off."),
  key("compiler", "harden", "word", flags, "Hardening of the executable.", ["off", "basic", "standard", "strict", "on", "true", "false"]),
  key("compiler", "jit-harden", "boolean", flags, "'false' turns the hardening of the JIT off."),
  key("compiler", "sanitize", "text", flags, "Sanitizers to build with: address, undefined, thread."),
  key("compiler", "gc-sections", "boolean", flags, "Drop the code the program does not use when linking."),
  key("compiler", "ieee754", "word", "types/numbers", "The revision of IEEE 754 the floating-point code follows.", ["2019", "2008", "1985", "ieee754-2019", "ieee754-2008", "ieee754-1985", "none"]),
  key("compiler", "fp-env", "word", "types/numbers", "Whether the floating-point environment can be changed.", ["default", "strict"]),
  key("compiler", "reflection-mode", "text", flags, "'all' keeps reflection data of every type."),
  key("compiler", "async-threads", "number", flags, "The number of threads that run async code."),
  key("compiler", "artifact-cache", "number", flags, "Seconds compiled artifacts stay in the cache."),
  key("compiler", "static-cache", "number", flags, "The same as 'artifact-cache'."),
  key("compiler", "no-cache", "boolean", flags, "Build without the cache."),
  key("compiler", "windowed", "boolean", flags, "Build a program without a console window."),
  key("compiler", "run-after-compile", "boolean", flags, "Run the program after building it."),
  key("compiler", "generate", "boolean", flags, "'false' skips the source generators."),
  key("compiler", "generator", "section", flags, "Settings of the code generator."),
  key("compiler", "logger", "section", flags, "Settings of the compiler's log."),

  key("output", "type", "word", "tooling/compiler", "What comes out.", ["executable", "exe", "library", "djlib", "static-library", "shared-library", "object"]),
  key("output", "target", "text", "tooling/compiler", "The machine: native (default), web, wasm or a target triple.", ["native", "web", "wasm"], true),
  key("output", "file", "text", "tooling/compiler", "The name of the output file."),
  key("output", "directory", "text", "tooling/compiler", "The folder of the output file."),

  key("generator", "optimization-level", "number", flags, "Not read by djinnc: use 'optimization:' under 'compiler:'."),
  key("logger", "level", "text", flags, "The level of the log."),
  key("logger", "type", "text", flags, "The kind of log."),
];

export interface Line {
  number: number;
  indent: number;
  /** The key of a 'name: value' line; undefined for an item of a list, a comment or a blank line. */
  key?: string;
  value: string;
  valueStart: number;
  section: Section;
  /** The key whose list this line is an item of. */
  list?: string;
  listDepth: number;
}

function uncomment(text: string): string {
  let quote = "";
  for (let i = 0; i < text.length; i++) {
    const c = text[i];
    if (quote) {
      quote = c === quote ? "" : quote;
    } else if (c === '"' || c === "'") {
      quote = c;
    } else if (c === "#" && (i === 0 || /\s/.test(text[i - 1]))) {
      return text.slice(0, i);
    }
  }
  return text;
}

export function read(text: string): Line[] {
  const lines: Line[] = [];
  const stack: { indent: number; name: Section }[] = [];
  let open: { key: string; indent: number } | undefined;
  text.split(/\r?\n/).forEach((raw, number) => {
    const body = uncomment(raw).trimEnd();
    const trimmed = body.trimStart();
    const indent = raw.length - raw.trimStart().length;
    if (trimmed && !open) {
      while (stack.length && indent <= stack[stack.length - 1].indent) {
        stack.pop();
      }
    }
    const section = stack.length ? stack[stack.length - 1].name : "";
    const line: Line = { number, indent, value: trimmed, valueStart: indent, section, list: open?.key, listDepth: open ? 1 : 0 };
    lines.push(line);
    if (open) {
      if (trimmed.startsWith("]")) {
        line.listDepth = 0;
      }
      if (trimmed.includes("]")) {
        open = undefined;
      }
      return;
    }
    const match = /^([A-Za-z][\w-]*):(\s*)(.*)$/.exec(trimmed);
    if (!match) {
      return;
    }
    line.key = match[1];
    line.value = match[3];
    line.valueStart = body.length - match[3].length;
    if (match[3].startsWith("[") && !match[3].includes("]")) {
      open = { key: match[1], indent };
    } else if (!match[3]) {
      const known = keys.find((k) => k.name === match[1]);
      stack.push({ indent, name: (known?.kind === "section" ? match[1] : section) as Section });
    }
  });
  return lines;
}

export function find(line: Line): Key | undefined {
  const name = line.key;
  return keys.find((k) => k.name === name && k.section === line.section) || keys.find((k) => k.name === name);
}

export function unquote(value: string): string {
  return value.replace(/^(["'])(.*)\1$/, "$2");
}

export interface Problem {
  line: number;
  start: number;
  end: number;
  message: string;
  error: boolean;
}

export function check(text: string): Problem[] {
  const problems: Problem[] = [];
  const seen = new Map<string, number>();
  for (const line of read(text)) {
    // what is under 'android:' belongs to the packaging tools
    if (!line.key || line.section === "android") {
      continue;
    }
    const name = line.key;
    const add = (start: number, length: number, message: string, error: boolean): void => {
      problems.push({ line: line.number, start, end: start + length, message, error });
    };
    const known = find(line);
    if (!known) {
      add(line.indent, name.length, `Unknown key '${name}': djinnc ignores it.`, false);
      continue;
    }
    if (known.section === "output" && line.section !== "output") {
      add(line.indent, name.length, `'${name}' only has an effect under 'output:'.`, false);
    }
    const place = `${line.section}.${name}`;
    const first = seen.get(place);
    if (first !== undefined) {
      add(line.indent, name.length, `'${name}' is already set on line ${first + 1}.`, false);
    }
    seen.set(place, line.number);
    const value = unquote(line.value);
    if (!line.value) {
      continue;
    }
    const length = line.value.length;
    if (known.kind === "boolean" && value !== "true" && value !== "false") {
      add(line.valueStart, length, `'${name}' is 'true' or 'false'.`, true);
    } else if (known.kind === "number" && !/^\d+$/.test(value)) {
      add(line.valueStart, length, `'${name}' is a whole number.`, true);
    } else if (known.kind === "word" && !known.values!.includes(value)) {
      add(line.valueStart, length, `Unknown value '${value}' of '${name}' (expected ${known.values!.join(", ")}).`, true);
    } else if (known.kind === "list" && known.values && !known.open) {
      for (const match of line.value.matchAll(/[^\[\]\s,'"]+/g)) {
        if (!known.values.includes(match[0])) {
          add(line.valueStart + match.index!, match[0].length, `Unknown value '${match[0]}' of '${name}' (expected ${known.values.join(", ")}).`, true);
        }
      }
    } else if (name === "language" && !/^\d+\.\d+(\.\d+)?$/.test(value)) {
      add(line.valueStart, length, "A language version is written 'major.minor' or 'major.minor.patch'.", true);
    }
  }
  return problems;
}

/** Two spaces a level, one space after the ':', no trailing space and no more than one blank line in a row. */
export function format(text: string): string {
  const lines = read(text);
  const raw = text.split(/\r?\n/);
  const indents: number[] = [];
  const out: string[] = [];
  let pending: string[] = [];
  let listBase = 0;
  for (const line of lines) {
    const trimmed = raw[line.number].trim();
    if (!trimmed) {
      pending.push("");
      continue;
    }
    if (trimmed.startsWith("#") && !line.list) {
      pending.push(trimmed);
      continue;
    }
    let depth: number;
    if (line.list) {
      depth = listBase + line.listDepth;
    } else {
      while (indents.length && line.indent < indents[indents.length - 1]) {
        indents.pop();
      }
      if (!indents.length || line.indent > indents[indents.length - 1]) {
        indents.push(line.indent);
      }
      depth = indents.length - 1;
      listBase = depth;
    }
    // a comment takes the indentation of the line it is about
    for (const comment of pending) {
      if (comment || (out.length && out[out.length - 1] !== "")) {
        out.push(comment && "  ".repeat(depth) + comment);
      }
    }
    pending = [];
    const body = line.key && !line.list ? trimmed.replace(/^([\w-]+):\s*/, "$1: ").trimEnd() : trimmed;
    out.push("  ".repeat(depth) + body);
  }
  out.push(...pending.filter((comment) => comment).map((comment) => comment));
  return out.join(text.includes("\r\n") ? "\r\n" : "\n") + (text.includes("\r\n") ? "\r\n" : "\n");
}

export function link(k: Key): string {
  return site + k.page;
}
