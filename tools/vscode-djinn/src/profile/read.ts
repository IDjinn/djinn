import * as fs from "fs";
import { parse } from "./parse";
import { ParseOptions, ProfileModel } from "./types";

/**
 * The samples of a `perf script` output, which blank lines separate. Read in chunks: a long recording is larger than the
 * longest string Node can hold.
 */
export async function* sampleBlocks(file: string, onRead?: (bytes: number) => void): AsyncGenerator<string> {
  let rows: string[] = [];
  let rest = "";
  for await (const chunk of fs.createReadStream(file, { encoding: "utf8" })) {
    const pieces = (rest + chunk).split("\n");
    rest = pieces.pop() || "";
    for (const row of pieces) {
      if (row.trim().length > 0) {
        rows.push(row);
      } else if (rows.length > 0) {
        yield rows.join("\n");
        rows = [];
      }
    }
    onRead?.(Buffer.byteLength(chunk as string));
  }
  if (rest.trim().length > 0) {
    rows.push(rest);
  }
  if (rows.length > 0) {
    yield rows.join("\n");
  }
}

export function parseFile(file: string, options: ParseOptions = {}, onRead?: (bytes: number) => void): Promise<ProfileModel> {
  return parse(sampleBlocks(file, onRead), options);
}
