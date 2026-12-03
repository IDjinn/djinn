// Persisted signals on the web (JavaScript): the server renders the defaults, the island adopts that HTML and then takes
// the values saved in localStorage ("dj:" keys); changes are saved, another tab's changes arrive through the "storage"
// event, and a storage that refuses (private mode, a full quota) leaves the app working for the visit.
//   node storage.mjs <app.js> <index.html>
import { readFileSync } from "node:fs";
import { load, check } from "./run.mjs";

const [, , program, pagePath] = process.argv;
const page = readFileSync(pagePath, "utf8").replaceAll("\r\n", "\n");

class FakeStorage {
    constructor(values = {}, refuse = false) { this.values = new Map(Object.entries(values)); this.refuse = refuse; }
    get length() { return this.values.size; }
    key(index) { return Array.from(this.values.keys())[index] ?? null; }
    getItem(key) { return this.values.has(key) ? this.values.get(key) : null; }
    setItem(key, value) {
        if (this.refuse) { const error = new Error("quota"); error.name = "QuotaExceededError"; throw error; }
        this.values.set(key, String(value));
    }
    removeItem(key) { this.values.delete(key); }
}

function start(store) {
    const listeners = [];
    const extra = {
        addEventListener(type, listener) { if (type === "storage") listeners.push(listener); },
    };
    if (store !== undefined) extra.localStorage = store;
    const loaded = load(program, "/", page, extra);
    loaded.storageEvent = (key) => { for (const listener of listeners) listener({ storageArea: store, key }); };
    return loaded;
}
const text = (document, selector) => document.querySelectorAll(selector).map((element) => element.textContent).join();
const settle = () => new Promise((resolve) => setTimeout(resolve, 0));

check(page.includes("<output class=\"count\">5</output>") && page.includes("is-light") && page.includes(">anon<"), "the server renders the defaults");

// nothing saved yet: the page is adopted as it is, and only what changes from the default is written
{
    const store = new FakeStorage();
    const { document, warnings } = start(store);
    await settle();
    check(warnings.length === 0, `no warning (${warnings.join("; ")})`);
    check(document.createdElements === 0, `the page is adopted (${document.createdElements} elements created)`);
    check(store.length === 0, `defaults are not written (${Array.from(store.values.keys())})`);
    document.fire("click", document.querySelector("[class=\"inc\"]"));
    check(text(document, "[class=\"count\"]") === "6", "the island is alive");
    check(store.getItem("dj:count") === "6", `a change is saved at once (${store.getItem("dj:count")})`);
    document.fire("click", document.querySelector("[class=\"dark\"]"));
    check(store.getItem("dj:dark") === "true" && document.querySelectorAll("[class=\"is-dark\"]").length === 1, "a bool is saved as true / false");
}

// values saved by an earlier visit: adoption sees the server's defaults, then the saved values arrive
{
    const store = new FakeStorage({ "dj:count": "9", "dj:dark": "true", "dj:name": "ana", "other": "x" });
    const { document, warnings, storageEvent } = start(store);
    check(warnings.length === 0, `adopting with saved values reports no mismatch (${warnings.join("; ")})`);
    await settle();
    check(text(document, "[class=\"count\"]") === "9", `the saved count is shown (${text(document, "[class=\"count\"]")})`);
    check(document.querySelectorAll("[class=\"is-dark\"]").length === 1, "the saved bool drives the branch");
    check(text(document, "[class=\"name\"]") === "ana", "the saved text is shown");
    check(store.getItem("dj:count") === "9", "taking the saved value does not write the default over it");

    store.setItem("dj:count", "3");
    storageEvent("dj:count");
    check(text(document, "[class=\"count\"]") === "3", `another tab's change arrives (${text(document, "[class=\"count\"]")})`);
    store.removeItem("dj:name");
    storageEvent("dj:name");
    check(text(document, "[class=\"name\"]") === "anon", "a key removed elsewhere goes back to the default");
    storageEvent("other");
    check(store.getItem("other") === "x", "keys of other code are left alone");
}

// a saved value of another type keeps the default
{
    const store = new FakeStorage({ "dj:count": "not a number" });
    const { document, warnings } = start(store);
    await settle();
    check(warnings.length === 0 && text(document, "[class=\"count\"]") === "5", "a value of another type gives the default");
}

// storage that refuses to write: a warning, and the app keeps working with the value in memory
{
    const store = new FakeStorage({}, true);
    const { document, warnings } = start(store);
    await settle();
    document.fire("click", document.querySelector("[class=\"inc\"]"));
    check(warnings.length === 1 && warnings[0].includes("storage refused 'count'"), `the refusal is reported (${warnings.join("; ")})`);
    check(text(document, "[class=\"count\"]") === "6", "and the app keeps working");
    document.fire("click", document.querySelector("[class=\"inc\"]"));
    check(text(document, "[class=\"count\"]") === "7" && warnings.length === 1, "later writes stay in memory without more warnings");
}

// no localStorage at all (an old browser, a sandboxed frame)
{
    const { document, warnings } = start(undefined);
    await settle();
    document.fire("click", document.querySelector("[class=\"inc\"]"));
    check(warnings.length === 0 && text(document, "[class=\"count\"]") === "6", "without localStorage the values live in memory");
}

console.log("PASS storage");
