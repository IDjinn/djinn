// The portable Media on the web: a page picks files with the browser's file input and gets URLs for <img> and <video>.
import { load, check } from "./run.mjs";

let counter = 0;
const extra = {
    URL: { createObjectURL: (file) => `blob:test/${file.name}-${++counter}` },
    navigator: {},
};
const { document } = load(process.argv[2], "/", null, extra);
const byId = (id) => document.getElementById(id);

check(byId("can-pick").textContent === "pick", "a browser can pick");
check(byId("can-browse").textContent === "no browse", "and cannot list a library");
check(byId("held").textContent === "held", "no permission is needed");
check(byId("picked").textContent === "", "nothing is picked yet");

// the file input the page makes: the test plays the user's choice
const inputs = [];
const make = document.createElement.bind(document);
document.createElement = (tag) => {
    const element = make(tag);
    if (tag === "input") {
        inputs.push(element);
        element.click = () => { element.opened = true; };
    }
    return element;
};
document.fire("click", byId("pick"));
check(inputs.length === 1 && inputs[0].opened, "pick opens a file input");
check(inputs[0].type === "file" && inputs[0].multiple === true, "for several files");
check(inputs[0].accept === "image/*,video/*", "of photos and videos");

inputs[0].files = [{ name: "a.jpg" }, { name: "b.mp4" }];
document.fire("change", inputs[0]);
check(byId("picked").textContent === "blob:test/a.jpg-1\nblob:test/b.mp4-2", "the chosen files come back as URLs: " + JSON.stringify(byId("picked").textContent));
check(Number(byId("answers").textContent) >= 2, "the answer changed Media.version()");

console.log("ok media on the web");
