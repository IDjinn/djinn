// The web host of libs/ui in client mode: the page is built from nothing, events reach the listeners, a field binds
// both ways, the router drives the address bar, and unsafe URLs never reach the DOM.
import { Document, serialize } from "../fake_dom.js";
import { run } from "../../../runtime/web/djinn.js";
import { check, waitFrames } from "./support.mjs";
import { createServer } from "node:http";

const server = createServer((request, response) => {
  response.setHeader("Connection", "close");
  response.end(request.url === "/greeting" ? "hello over HTTP" : "");
});
await new Promise((listening) => server.listen(38521, "127.0.0.1", listening));

const document = new Document();
const location = { pathname: "/", search: "", hash: "" };
const pushed = [];
globalThis.location = location;
globalThis.history = { pushState: (state, title, path) => { pushed.push(path); location.pathname = path; } };

const program = await run(process.argv[2], { document, location });
const byId = (id) => document.getElementById(id);

check(byId("count") && byId("count").textContent === "1", "the counter shows its start");
check(byId("parity").localName === "b" && byId("parity").textContent === "odd", "1 is odd");
check(document.querySelector("style[data-djinn]") && document.querySelector("style[data-djinn]").textContent.includes("--ui-"), "the theme is in a <style>");

document.fire("click", byId("inc"));
check(byId("count").textContent === "2", "a click updates the count");
check(byId("parity").localName === "small" && byId("parity").textContent === "even", "the region swapped its branch");

document.fire("click", byId("inc").firstChild ?? byId("inc"));
check(byId("count").textContent === "3", "a click on a child reaches the button");

const input = document.querySelector("input");
check(input && input.value === "world", "the field shows the signal");
input.value = "djinn";
document.fire("input", input);
check(byId("echo").textContent === "hello djinn", "typing sets the signal");

check(byId("where").textContent === "/", "the router starts at the page's path");
const click = document.fire("click", byId("go"));
check(byId("where").textContent === "/about", "navigating updates the view");
check(pushed.includes("/about"), "navigating pushes the address bar");
check(click.defaultPrevented, "a click that navigates cancels the browser's default");

check(byId("bad").getAttribute("href") === "about:invalid#blocked", "a javascript: URL is blocked");

check(!serialize(document.body).includes("dj-invalid"), "no invalid tags");

const later = (milliseconds) => new Promise((done) => setTimeout(done, milliseconds));
await later(60);
check(byId("total").textContent === "42", "a resource is fetched while the page runs: " + byId("total").textContent);
document.fire("click", byId("save"));
check(byId("saved").textContent === "0", "an async handler returns before it finishes");
await later(60);
check(byId("saved").textContent === "1", "and finishes later: " + byId("saved").textContent);
check(byId("wait") === null && byId("retry") && byId("retry").textContent === "no signal", "a failure reaches the ErrorBoundary");
document.fire("click", byId("fix"));
document.fire("click", byId("retry"));
await later(60);
check(byId("retry") === null && byId("status").textContent === "signal", "retry asks again");
for (let turn = 0; turn < 40 && !byId("greeting"); turn++) await later(25);
check(byId("greeting") && byId("greeting").textContent === "hello over HTTP", "HttpClient fetches over the network: " + byId("remote").textContent);
server.close();
await waitFrames(program);
console.log("PASS client");
