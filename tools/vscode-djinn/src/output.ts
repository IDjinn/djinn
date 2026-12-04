// What a project builds ('type:' under 'output:' in djinn.proj) and the machine it builds it for ('target:' there).
// The rules mirror djinnc/src/driver/output_kind.djinn. No vscode import: build.ts and the tests use it as it is.

import { OutputType } from "./types";

export const OUTPUT_TYPES: { type: OutputType; label: string; detail: string }[] = [
  { type: "executable", label: "Executable", detail: "A program with a main()" },
  { type: "library", label: "Djinn library (.djlib)", detail: "Imported by other Djinn projects" },
  { type: "static-library", label: "Static library (.lib / .a)", detail: "For foreign programs; link the Djinn runtime with it" },
  { type: "shared-library", label: "Shared library (.dll / .so / .dylib)", detail: "Exports the [Export] functions, runtime included" },
  { type: "object", label: "Object file (.obj / .o)", detail: "Compiled and not linked" },
];

export const MACHINES: { target: string; label: string; detail: string }[] = [
  { target: "native", label: "This machine", detail: "The default" },
  { target: "wasm", label: "WebAssembly", detail: "wasm32-unknown-unknown" },
  { target: "web", label: "Web (JavaScript)", detail: "Executables only" },
];

export function parseOutputType(text: string | undefined): OutputType | undefined {
  if (text === "exe") {
    return "executable";
  }
  if (text === "djlib") {
    return "library";
  }
  return OUTPUT_TYPES.find((entry) => entry.type === text)?.type;
}

/** The machine as djinnc reads it; undefined for the host. */
export function parseMachine(text: string | undefined): string | undefined {
  return !text || text === "native" ? undefined : text;
}

interface OutputSection {
  /** The line of 'output:', -1 when there is none. */
  start: number;
  /** The first line after the section. */
  end: number;
}

function indentOf(line: string): number {
  return line.length - line.trimStart().length;
}

function findSection(lines: string[]): OutputSection {
  const start = lines.findIndex((line) => /^\s*output:/.test(line));
  if (start < 0) {
    return { start, end: -1 };
  }
  let end = start + 1;
  while (end < lines.length) {
    const content = lines[end].trim();
    if (content !== "" && !content.startsWith("#") && indentOf(lines[end]) <= indentOf(lines[start])) {
      break;
    }
    end++;
  }
  return { start, end };
}

function word(text: string): string {
  const match = /^\s*(?:"([^"]*)"|'([^']*)'|([^\s#]*))/.exec(text);
  return match ? match[1] ?? match[2] ?? match[3] ?? "" : "";
}

/** The output type and machine a djinn.proj declares; 'library-mode: true' stands for a library. */
export function readOutput(manifest: string): { type: OutputType; target?: string } {
  const lines = manifest.split(/\r?\n/);
  const section = findSection(lines);
  const pick = (key: string): string | undefined => {
    for (let i = section.start + 1; section.start >= 0 && i < section.end; i++) {
      const match = new RegExp(`^\\s*${key}:(.*)$`).exec(lines[i]);
      if (match) {
        return word(match[1]);
      }
    }
    return undefined;
  };
  const older: OutputType = /^\s*library-mode:\s*["']?true/m.test(manifest) ? "library" : "executable";
  return { type: parseOutputType(pick("type")) ?? older, target: parseMachine(pick("target")) };
}

const OUTPUT_EXTENSION = /\.(djlib|lib|a|dll|so|dylib|obj|o|wasm|exe)$/i;

/**
 * `manifest` with the given output type and machine written in its 'output:' section. 'library-mode:' goes away, and so
 * does the extension of 'file:', which belongs to the old type: djinnc adds the right one.
 */
export function writeOutput(manifest: string, type: OutputType, target: string | undefined): string {
  const newline = manifest.includes("\r\n") ? "\r\n" : "\n";
  let lines = manifest.split(/\r?\n/).filter((line) => !/^\s*library-mode:/.test(line));
  let section = findSection(lines);
  if (section.start < 0) {
    let compiler = lines.findIndex((line) => /^compiler:/.test(line));
    if (compiler < 0) {
      lines.push("compiler:");
      compiler = lines.length - 1;
    }
    lines.splice(compiler + 1, 0, "  output:");
    section = findSection(lines);
  }
  const head = lines.slice(0, section.start + 1);
  const body = lines.slice(section.start + 1, section.end);
  const tail = lines.slice(section.end);
  const first = body.find((line) => line.trim() !== "" && !line.trim().startsWith("#"));
  const pad = " ".repeat(first ? indentOf(first) : indentOf(lines[section.start]) + 2);
  const kept = body
    .filter((line) => !/^\s*(type|target):/.test(line))
    .map((line) => line.replace(/^(\s*file:\s*["']?)([^"'#]*?)(["']?\s*(?:#.*)?)$/, (_all, before: string, name: string, after: string) => `${before}${name.replace(OUTPUT_EXTENSION, "")}${after}`));
  const added = [`${pad}type: "${type}"`];
  if (target) {
    added.push(`${pad}target: "${target}"`);
  }
  lines = [...head, ...added, ...kept, ...tail];
  return lines.join(newline);
}

const NATIVE_OS: Record<string, string> = { win32: "windows", darwin: "macos" };

/** The file djinnc writes for `name`, whose extension is kept when it has one. */
export function outputFileName(name: string, type: OutputType, target: string | undefined, platform: string): string {
  const system = target ?? NATIVE_OS[platform] ?? "linux";
  const windows = /windows|win32/.test(system);
  if (target === "web" || target === "js") {
    return `${name.replace(/\.js$/i, "")}.js`;
  }
  const wasm = /^wasm/.test(system);
  if (type === "executable") {
    if (wasm) {
      return /\.wasm$/i.test(name) ? name : `${name}.wasm`;
    }
    return windows && !/\.exe$/i.test(name) ? `${name}.exe` : name;
  }
  if (name.includes(".")) {
    return name;
  }
  if (type === "library") {
    return `${name}.djlib`;
  }
  if (type === "static-library") {
    return `${name}${windows ? ".lib" : ".a"}`;
  }
  if (type === "object") {
    return `${name}${windows ? ".obj" : ".o"}`;
  }
  return `${name}${windows ? ".dll" : /darwin|macos/.test(system) ? ".dylib" : ".so"}`;
}

/** Why what a build produces cannot be started here, undefined when it can. */
export function notRunnable(type: OutputType, target: string | undefined): string | undefined {
  if (type === "library") {
    return "This project is a library (.djlib): it has no entry point to run or debug.";
  }
  if (type !== "executable") {
    return `This project builds a ${type.replace("-", " ")}: it has no entry point to run or debug.`;
  }
  if (target) {
    return `This project builds for ${target}: it cannot be run or debugged on this machine from here.`;
  }
  return undefined;
}
