// Async handlers, resources and background work of the ui library on the web.
import { createServer } from "node:http";
import { load, check, settle } from "./run.mjs";

const server = createServer((request, response) => {
  response.setHeader("Connection", "close");
  response.end(request.url === "/greeting" ? "hello over HTTP" : "");
});
await new Promise((listening) => server.listen(38519, "127.0.0.1", listening));

const { document } = load(process.argv[2]);
const byId = (id) => document.getElementById(id);
const text = (id) => byId(id).textContent;

check(text("total") === "0" && text("busy") === "loading", "a resource starts with its initial value");
const holder = (id) => byId(id).parentNode;
check(text("suspended").includes("0") && holder("inside").getAttribute("hidden") !== null, "Suspense hides its content while it loads");
check(byId("suspended").textContent !== "" && byId("wait") !== null, "and shows the fallback");
await settle(60);
check(text("total") === "20" && text("busy") === "ready", "and then holds the fetched one: " + text("total"));

document.fire("click", byId("save"));
document.fire("click", byId("save"));
check(text("saved") === "0", "an async handler returns before it finishes");
await settle(60);
check(text("saved") === "2", "and finishes later: " + text("saved"));

document.fire("click", byId("next"));
check(text("busy") === "loading" && text("total") === "20", "a signal the fetch reads starts it again");
await settle(60);
check(text("total") === "22", "with the new value: " + text("total"));

document.fire("click", byId("heavy"));
await settle(60);
check(text("computed") === "42", "background work resumes the task: " + text("computed"));

check(text("inside") === "42" && holder("inside").getAttribute("hidden") === null, "Suspense shows its content when the data is in");
check(byId("wait") === null && byId("retry") && text("retry") === "no signal", "a failure reaches the ErrorBoundary");
document.fire("click", byId("fix"));
document.fire("click", byId("retry"));
await settle(60);
check(byId("retry") === null && text("status") === "signal", "retry asks again: " + text("status"));

for (let turn = 0; turn < 40 && !byId("greeting"); turn++) await settle(25);
check(byId("greeting") && text("greeting") === "hello over HTTP", "HttpClient fetches over the network");
server.close();

console.log("ok async on the web");
