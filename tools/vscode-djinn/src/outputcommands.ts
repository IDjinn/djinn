// Choosing what a project builds: once ("Build As") or for good, in its djinn.proj.

import * as fs from "fs";
import * as path from "path";
import * as vscode from "vscode";
import * as build from "./build";
import * as outputs from "./output";
import { runTask } from "./tasks";
import * as toolchain from "./toolchain";
import { OutputType, ServerInfo } from "./types";

interface Choice {
  outputType: OutputType;
  machine: string;
}

async function choose(currentType: OutputType, currentMachine: string): Promise<Choice | undefined> {
  const mark = (current: boolean): string => (current ? "current" : "");
  const type = await vscode.window.showQuickPick(
    outputs.OUTPUT_TYPES.map((entry) => ({ label: entry.label, detail: entry.detail, description: mark(entry.type === currentType), value: entry.type })),
    { title: "Djinn: what to build" }
  );
  if (!type) {
    return undefined;
  }
  const typed = { label: "Another triple...", detail: "For example aarch64-linux-android26", description: "", value: "" };
  // only executables become JavaScript, and a shared library has no WebAssembly form
  const offered = outputs.MACHINES.filter((entry) => (entry.target !== "web" || type.value === "executable") && (entry.target !== "wasm" || type.value !== "shared-library"));
  const machine = await vscode.window.showQuickPick(
    [...offered.map((entry) => ({ label: entry.label, detail: entry.detail, description: mark(entry.target === currentMachine), value: entry.target })), typed],
    { title: "Djinn: for which machine" }
  );
  if (!machine) {
    return undefined;
  }
  const value = machine.value || (await vscode.window.showInputBox({ title: "Djinn: target triple" }))?.trim();
  return value ? { outputType: type.value, machine: value } : undefined;
}

export async function buildAs(getInfo: () => Promise<ServerInfo | undefined>): Promise<void> {
  const target = toolchain.resolveTarget();
  if (!target) {
    vscode.window.showWarningMessage("Open a Djinn file or folder first.");
    return;
  }
  const plan = build.describe(target);
  const choice = await choose(plan.outputType, plan.target ?? "native");
  if (choice) {
    await runTask("build", getInfo, target, choice);
  }
}

export async function setOutput(): Promise<void> {
  const target = toolchain.resolveTarget();
  const manifest = target ? path.join(target, "djinn.proj") : undefined;
  if (!manifest || !fs.existsSync(manifest)) {
    vscode.window.showWarningMessage("Open a Djinn project (a folder with a djinn.proj) first.");
    return;
  }
  const document = await vscode.workspace.openTextDocument(manifest);
  const current = outputs.readOutput(document.getText());
  const choice = await choose(current.type, current.target ?? "native");
  if (!choice) {
    return;
  }
  const text = outputs.writeOutput(document.getText(), choice.outputType, outputs.parseMachine(choice.machine));
  const edit = new vscode.WorkspaceEdit();
  edit.replace(document.uri, new vscode.Range(0, 0, document.lineCount, 0), text);
  await vscode.workspace.applyEdit(edit);
  await document.save();
  await vscode.window.showTextDocument(document);
}
