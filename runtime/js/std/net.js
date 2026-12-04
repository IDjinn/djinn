// std::net::HttpClient: one fetch per request. The codes are the values of HttpFailure; a request never rejects.
const $httpRequest = async (method, url, headers, body, timeout, limit) => {
  const failed = (code, status = 0) => ({ status, code, body: "", headers: "" });
  let request;
  try {
    const sent = new Headers();
    for (const line of headers.split("\n")) {
      const at = line.indexOf(":");
      if (at > 0) sent.append(line.slice(0, at).trim(), line.slice(at + 1).trim());
    }
    const base = typeof location === "object" ? location.href : undefined;
    const address = new URL(url, base);
    if (address.protocol !== "http:" && address.protocol !== "https:") return failed(1);
    request = new Request(address, { method, headers: sent, body: body === "" ? undefined : body, signal: AbortSignal.timeout(timeout) });
  } catch {
    return failed(1);
  }
  try {
    const response = await fetch(request);
    const chunks = [];
    let length = 0;
    if (response.body) {
      for await (const chunk of response.body) {
        length += chunk.length;
        if (length > limit) return failed(5, response.status);
        chunks.push(chunk);
      }
    }
    const text = await new Blob(chunks).text();
    const received = [...response.headers].map(([name, value]) => name + ": " + value).join("\r\n");
    return { status: response.status, code: 0, body: text, headers: received };
  } catch (error) {
    return failed(error && error.name === "TimeoutError" ? 3 : 2);
  }
};

const $httpHeader = (headers, name) => {
  const wanted = name.toLowerCase() + ":";
  const line = headers.split("\n").find((one) => one.toLowerCase().startsWith(wanted));
  return line === undefined ? "" : line.slice(wanted.length).trim();
};
