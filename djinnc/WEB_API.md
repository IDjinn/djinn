# Djinn — Web API framework (`std::web`)

**Status:** design proposal. Nothing here is implemented except where marked **[exists]**.
**Scope:** an ASP.NET Core–style framework for HTTP APIs in the std (`std::web`): controllers, routing, request
binding, validation, typed responses, serialization, authentication, throttling and a static dependency injection
container. Only `djinnc` is in scope; the C++ stage0 is obsolete.
**Mechanism (decided):** procedural attributes generate the typed dispatch code, **static (compile-time) reflection**
drives binding, validation and serialization, and the **DI container is resolved at compile time**. Nothing is looked
up or invoked through runtime reflection on the request path.

**Markers:** **[exists]** is on `master`; **[proposed]** is the recommended design; **[later]** is worth doing only after
the rest works.

---

## 1. Goals and non-goals

Goals:

- Write an API the way it reads in C#: a controller struct, one method per endpoint, attributes for routes, auth and
  limits, plain structs for requests and responses.
- **Typed responses.** An endpoint returns a `union`; each variant declares its HTTP status. The compiler knows every
  response an endpoint can produce, which also gives OpenAPI for free.
- **No runtime dispatch.** Routes, binders, serializers and the service graph are generated per type at compile time.
  A missing service, an unknown route parameter or an unserializable field is a compile error, not a 500.
- **Secure by default.** Authentication required unless opted out, request size and time limits on, secrets never
  logged or serialized out, error details never leaked to clients.
- Errors are values: endpoints return results or throw typed errors (`throws(E)`); there are no exceptions.

Non-goals (for now): server-side HTML rendering (that is `libs/ui`), WebSockets, HTTP/2 and HTTP/3, gRPC.

---

## 2. Review of the concept example

The starting point was this sketch:

```djinn
enum StatusCode { OK = 200, Unauthorized = 401, TooManyRequests = 429, ServerError = 500 }

enum LoginResponse {
    Sucess(StatusCode.OK, string token, string userId, string userName),
    InvalidCredentials(StatusCode.Unauthorized, Duration? retryAfter = Duration.from_seconds(5)),
    InternalError(StatusCode.ServerError, string? message)
}

[Controller("/login")]
[AllowUnauthenticated]
struct LoginController {
    [Post]
    [Throttle(requests: 5, Duration.from_seconds(60))]
    public task<LoginResponse> login(LoginRequest request) { ... }
}

[Serializable(JSON | XML)]
[JsonSerialize]
struct User { string id; string name; string email; [NoSerialize] string token; }
```

Suggested changes:

| # | Original | Suggestion | Why |
|---|---|---|---|
| 1 | `enum LoginResponse { Sucess(...) }` | `union LoginResponse { Success(...) }` | Only `union` variants carry payloads **[exists]**; an `enum` with a payload is `ENUM_WITH_PAYLOAD`. Typo `Sucess`. |
| 2 | `Sucess(StatusCode.OK, ...)` | `[Status(HttpStatus::Ok)] Success(...)` | A payload slot holds a value of a type, not a constant. The status is metadata of the variant, so it belongs in an attribute. Needs attributes on union variants (§9). |
| 3 | user-defined `enum StatusCode` | std `enum HttpStatus` in `std::net` | Every API needs the full list. Explicit values (`Ok = 200`) already work **[exists]**. Shared by the HTTP client (`HttpResponse.status`). |
| 4 | `string userId, string userName` | `string user_id, string user_name` | Fields are snake_case in the std. JSON names come from a naming policy (camelCase by default, §7.5), so the wire format still says `userId`. |
| 5 | `Duration? retryAfter = Duration.from_seconds(5)` | `[Header("Retry-After")] Duration retry_after = Duration.from_seconds(5)` | Union payloads are positional today, without names or defaults; named payloads with defaults are a language change (§9). A payload can be sent as a header instead of in the body. `Retry-After` normally belongs to 429/503, which `[Throttle]` already produces; on a 401 it only makes sense for an account lockout. |
| 6 | `InternalError(StatusCode.ServerError, string? message)` | remove it | Unhandled errors are turned into a 500 `application/problem+json` by the host, with a trace id and no internal text. Declaring it per endpoint invites leaking `message`. |
| 7 | `[Throttle(requests: 5, Duration.from_seconds(60))]` | `[Throttle(5, per: Duration.from_seconds(60), by: ThrottleKey::ClientIp)]` | A positional argument after a named one is confusing. A limiter needs a key (client IP, user, API key). Rejections are a 429 with `Retry-After`, produced by the framework and listed in OpenAPI. `Duration.from_seconds` is `constexpr` **[exists]**, so it can be an attribute argument (to verify, §9). |
| 8 | `public task<LoginResponse> login(...)` | `task<LoginResponse> login(...)` | Members are accessible by default; only `private` restricts **[exists]**. A method that returns `task<T>` and uses `await` is async without `async` **[exists]**. |
| 9 | `await authenticate(...)` (free function) | an injected service: `auth.authenticate(...)` | Dependencies come from the static DI container (§6), so tests can swap them and the graph is checked at compile time. |
| 10 | `login(LoginRequest request)` | `login([Body] LoginRequest request)` (or inferred) | Binding source should be visible. Rule: struct parameters bind from the body, scalars from the route, then the query; `[Body]`, `[Route]`, `[Query]`, `[Header]`, `[Form]` override it. |
| 11 | `string password;` | `[Sensitive, Length(min: 8, max: 128)] string password;` | `[Sensitive]` is redacted from logs and never serialized out. Validation attributes produce an automatic 400 before the action runs. |
| 12 | `[Serializable(JSON \| XML)]` + `[JsonSerialize]` | `[Serializable]` | One attribute. The format comes from content negotiation (`Accept`/`Content-Type`). Restrict only when needed: `[Serializable(formats: Formats.JSON)]`. |
| 13 | `[NoSerialize] string token;` | `[Sensitive] string token;` (or `[Ignore]`) | `[Ignore]` skips a field in every format; `[Sensitive]` also redacts it from logs and diagnostics, which is what a token needs. `[Name("...")]` renames a field on the wire. |
| 14 | `[AllowUnauthenticated]` | keep | Authentication is required by default; opting out must be explicit. |

---

## 3. Revised example

```djinn
import std::sys;
import std::net;
import std::web;

struct LoginRequest {
    [Length(min: 1, max: 64)] string username;
    [Sensitive, Length(min: 8, max: 128)] string password;
}

union LoginResponse {
    [Status(HttpStatus::Ok)]
    Success(string token, string user_id, string user_name),

    [Status(HttpStatus::Unauthorized)]
    InvalidCredentials([Header("Retry-After")] Duration retry_after = Duration.from_seconds(5)),
}

// A service contract. Interfaces are compile-time constraints, so a controller that needs one
// takes it as a generic parameter; the composition root (§6) picks the implementation.
interface Authenticator {
    task<User?> authenticate(str username, str password);
}

[Controller("/login")]
[AllowUnauthenticated]
struct LoginController<Auth> where Auth : Authenticator {
    Auth auth;            // injected
    TokenIssuer tokens;   // injected (concrete type)

    [Post]
    [Throttle(5, per: Duration.from_seconds(60), by: ThrottleKey::ClientIp)]
    task<LoginResponse> login([Body] LoginRequest request) {
        User? user = await auth.authenticate(request.username, request.password);
        if (user is Value found) {
            return LoginResponse::Success(tokens.issue(found), found.id, found.name);
        }
        return LoginResponse::InvalidCredentials();
    }
}

[Serializable]
struct User {
    string id;
    string name;
    string email;
    // A credential stored with the user (a refresh or API token): never written when a User is serialized and redacted
    // from logs. The token a login hands out travels in LoginResponse::Success, which is not Sensitive.
    [Sensitive] string token;
}

// The composition root: every service and its lifetime, checked at compile time.
[Services]
struct AppServices {
    [Singleton] DbAuthenticator auth;      // DbAuthenticator implements Authenticator
    [Singleton] TokenIssuer tokens;
    [Scoped]    DbSession session;         // one per request
}

i32 main() {
    WebHost<AppServices> host = WebHost<AppServices>.create(WebOptions { port: 8080 });
    host.map<LoginController<DbAuthenticator>>();
    return host.run().sync;
}
```

What the framework does with it, per request to `POST /login`:

1. The host parses the request; the router matches `/login` + `POST` to the generated dispatch entry.
2. `[Throttle]` checks the client IP bucket; over the limit → 429 + `Retry-After`, the action never runs.
3. `[AllowUnauthenticated]` skips the authentication filter.
4. The body is parsed (JSON by `Content-Type`) into `LoginRequest` by a binder generated for that type; a syntax error
   or a `[Length]` failure → 400 `application/problem+json` listing the fields.
5. A request scope is opened; `LoginController<DbAuthenticator>` is built from the scope (`auth` is the singleton,
   scoped services are created once for this request).
6. The action runs. The returned variant picks the status from `[Status]`, `[Header]` payloads become headers, the rest
   is serialized as the body with the negotiated format.
7. The scope is disposed (scoped services, request arena).

---

## 4. Architecture

```
std::net   socket (TCP)  ──►  HttpServer (HTTP/1.1 parser, keep-alive, limits)            [exists]  
std::web   WebHost<Services> ──► pipeline: logging ► errors ► throttle ► auth ► routing     [proposed]
              │                                                  │
              │                       generated per controller:  ▼
              │                       dispatch table  ──► binder<T> ► validator<T> ► action ► writer<R>
              ▼
           services: generated composition root (singletons, per-request scope)
std::web::json / std::web::xml   reader + writer driven by static reflection            [proposed / later]
```

- **`std::net::HttpServer<H>`** **[exists]**: HTTP/1.1 over `std::net::Socket`: request line, headers, body by
  `Content-Length` and chunked, keep-alive, limits (header size, body size, header count, read/idle timeouts). It knows
  nothing about controllers and is usable on its own with any `HttpHandler`.
- **`std::web::WebHost<S>`** [proposed]: owns the server, the services `S`, the route table and the pipeline.
- **Pipeline / middleware** [proposed]: a fixed, ordered list of filters known at compile time. A filter is a struct
  with `task<FilterResult> before(HttpContext* ctx)` and optionally `after`. User filters are registered with
  `host.use<MyFilter>()` and attached per controller or action with `[Filter(MyFilter)]` **[later]**. Since there is no
  dynamic dispatch, the pipeline is a generated chain of direct calls.
- **`HttpContext`** [proposed]: request (method, path, query, headers, body bytes), response builder, route values,
  the authenticated principal, the request scope, the request arena, a trace id, and a cancellation flag.

### 4.1 Threading

The scheduler runs every coroutine on one event-loop thread today (`DJINN_SCHEDULE_ON_POOL 0` in
`runtime/scheduler.c`) **[exists]**. That is enough for I/O-bound APIs. CPU-heavy actions must move work off the loop
with the background-worker API (`__djinn_background_run`, wrapped in `libs/ui/src/tasks/tasks.djinn`) **[exists]**.
A multi-threaded host (one loop per core, `SO_REUSEPORT` or an accept loop handing sockets out) is **[later]** and
needs the pool scheduler.

---

## 5. Static reflection

Binding, validation, serialization and OpenAPI all need to walk the fields of a type and read their attributes.
`std::cli` does this with runtime reflection **[exists]** (`std/cli/spec.djinn`, `[ReflectTypeArguments]`, writes at
field offsets). For a server that is the wrong trade: it costs per request, it needs every type reflected, and it cannot
fail at compile time. The proposal is to do the same walk at compile time.

### 5.1 What exists

- `Type#fields`, `#methods`, `#properties`, `#attributes`, `#constructors`, `#interfaces` give **constant lists**
  **[exists]** (`GRAMMAR.md`, "Reflection and member queries"), but code cannot iterate them to generate code.
- `$inspect T { generate { ... } }` appends a fixed set of members to `T` **[exists]**.
- `proc attribute` handlers see tokens, not types **[exists]**, and run only on top-level declarations.

### 5.2 Proposal: `$for` over members in generic code

```djinn
// Generated once per T when instantiated (monomorphized), like any generic.
void write_json<T>(JsonWriter* out, T* value) {
    out.begin_object();
    $for (field f in T#fields) {
        $if (!f.has<Ignore>() && !f.has<Sensitive>()) {
            out.key(f.wire_name());          // [Name] or the naming policy, a constant
            write_json(out, &value.$(f));     // value.$(f): field access by compile-time member
        }
    }
    out.end_object();
}
```

- `$for (field f in T#fields) { ... }` unrolls the body once per field. `f` is a compile-time member: `f.name`
  (constant `str`), `f.type` (usable as a type: `f.type x;`), `f.has<A>()`, `f.attribute<A>()` (the constant attribute
  value, typed), `value.$(f)` (field access).
- `$if (constant) { ... }` drops the branch that is not taken, so `write_json(out, &value.$(f))` is only checked for
  fields that are actually written. Without it every branch must type-check for every field.
- Same for `T#methods` (`m.name`, `m.params`, `m.returns`, `m.attribute<A>()`, `$call(target, m, args...)`) and for
  union variants: `$for (variant v in T#variants)` with `v.attribute<Status>()` and `v.payload`.
- An error inside the unrolled body points at both the template line and the field (`in field 'password' of
  LoginRequest`).

This is a language feature on its own (it also serves `std::cli`, equality/hash derivation, ORMs, test fixtures) and
is the main compiler prerequisite of the framework. It belongs in `djinnc/src/semantic` next to generic instantiation.

### 5.3 What the proc attributes still do

Static reflection works inside a generic body, but something has to *find* the controllers and their actions and emit
the code that names them. That is the job of a proc attribute **[exists as a mechanism]**:

- `[Controller("/prefix")]` reads the struct's tokens: the method names, their `[Get]/[Post]/[Put]/[Patch]/[Delete]`
  route attributes, their parameter names and the type tokens. It keeps the struct as written (stripping nothing,
  because the route attributes are ordinary declared attributes) and appends a static member:

  ```djinn
  // generated
  static void __web_routes(RouteTable<Self>* routes) {
      routes.add(HttpMethod::Post, "/login", LoginController.__web_login);
  }
  static task<HttpResult> __web_login(Self* controller, HttpContext* ctx) {
      result<LoginRequest, BindErrors> bound = await Bind.body<LoginRequest>(ctx);
      if (bound is Ok request) {
          return Results.of<LoginResponse>(ctx, await controller.login(request));
      }
      return Results.bad_request(ctx, bound);
  }
  ```

- The generated code calls generic functions (`Bind.body<T>`, `Validate.check<T>`, `Results.of<R>`) that use `$for`.
  The macro never needs type information; the type checker checks the generated calls normally.
- This avoids the current limit that reflective invoke thunks skip async methods
  (`can_invoke` in `djinnc/src/codegen/code_generator_reflection.djinn`) **[exists]**: actions are called directly.

---

## 6. Static dependency injection

C#'s container resolves services by type at run time. Djinn has no runtime-typed values for interfaces (interfaces
are compile-time constraints only **[exists]**), so the container is resolved at compile time instead.

### 6.1 Declaring services

```djinn
[Services]
struct AppServices {
    [Singleton] DbAuthenticator auth;
    [Singleton] TokenIssuer tokens;
    [Singleton] Clock clock = SystemClock();      // an explicit factory/default
    [Scoped]    DbSession session;
    [Transient] PasswordHasher hasher;
}
```

- `[Singleton]`: created once when the host starts, disposed when it stops.
- `[Scoped]`: created at most once per request, on first use, disposed with the request scope.
- `[Transient]`: a new value every time it is injected.
- A service struct receives its own dependencies the same way: as fields resolved by type, or through a constructor
  whose parameters are resolved by type.

### 6.2 Resolution rules (all compile-time)

- A dependency of type `T` resolves to the single service field whose type is `T`. Zero or more than one match is a
  compile error naming the consumer, the field and the candidates.
- A dependency on a constraint is written as a generic parameter: `struct LoginController<Auth> where Auth :
  Authenticator`. Mapping the controller (`host.map<LoginController<DbAuthenticator>>()`) picks the implementation;
  the resolver then finds the `DbAuthenticator` service. Tests map `LoginController<FakeAuthenticator>`.
- **Captive dependencies** are errors: a singleton may not depend on a scoped or transient service.
- Cycles are errors, reported with the path (`A -> B -> A`).
- Controllers are scoped (one per request) unless marked `[Singleton]`.
- Disposal follows the std `Disposable` interface, in reverse creation order.

### 6.3 Implementation

`[Services]` is a proc attribute that generates, for `AppServices`:

- `AppServices.create()`, building the singletons in dependency order;
- `struct AppServices.Scope` with one `optional` slot per scoped service and `get_<name>()` accessors;
- `resolve<T>(Scope*)`, a generic dispatched with `$for (field f in AppServices#fields) $if (f.type == T)`.

Because every lookup is a compile-time field access, injection costs the same as passing the value by hand.

### 6.4 Other ways to register services

The `[Services]` struct is the canonical form: one place lists every service, and the generated code reads it with
static reflection (§5). Two other front ends can produce the same struct, so the resolver and its checks stay one
implementation:

1. **Discovery by attribute** **[later]**. Services carry their lifetime themselves and are found by scanning the
   program, as ASP.NET's assembly scanning does:

   ```djinn
   [Service(Lifetime::Scoped)]
   struct DbSession { ... }

   WebHost<discover_services!()> host = ...;   // every [Service] type of the program and its libraries
   ```

   Needs a compile-time query the language does not have: "every type with attribute `A`" (a `$types_with<A>()` list
   for `$for`). A proc attribute cannot do it, since it sees only the tokens of its own item. The trade-off is
   implicit wiring: two implementations of one constraint both get registered (a compile error the user resolves
   with an explicit entry), and reading the composition root no longer shows what is in the container.

2. **A configure method**, like C#'s `IServiceCollection` / `services.AddScoped<T>()` **[proposed]**:

   ```djinn
   [Services]
   static void configure(ServiceBuilder* services) {
       services.singleton<DbAuthenticator>();
       services.singleton<Clock>(SystemClock());
       services.scoped<DbSession>();
       services.transient<PasswordHasher>();
       services.add_jwt_auth(JwtOptions { ... });     // a library's own registrations, as an extension method
       if constexpr (Build.is_debug) {
           services.singleton<Mailer>(ConsoleMailer());
       }
   }
   ```

   The proc attribute reads the calls (their type arguments and factory expressions) and generates the same
   `AppServices` struct as §6.1, so lifetimes, captive dependencies and cycles are still compile errors. Only
   straight-line calls and `if constexpr` are accepted: a registration that depends on a run-time value would make the
   graph unknown at compile time. Its advantage over the struct is composition: a library (auth, database, mail) can
   ship one `add_<feature>` method that registers its services and options, as ASP.NET packages do.

Recommendation: ship the struct first (phase 4), the configure method with it or right after (it is a front end over
the same generator), and discovery only once the language has the attribute query.

---

## 7. Endpoints

### 7.1 Routing

- `[Controller("/users")]` sets the prefix; `[Get("/{id}")]`, `[Post]`, `[Put("/{id}")]`, `[Patch]`, `[Delete]` set the
  method and the rest of the path. `[Route("/x", methods: ...)]` covers the rare multi-method case.
- Templates: literal segments, `{name}` (bound to a parameter of the same name, its type checks the segment:
  `{id}` + `i64 id` rejects `abc` with 404), `{name?}` optional, `{*rest}` catch-all.
- Conflicts (two actions with the same method and template) are compile errors. Order: literal > parameter >
  catch-all.
- The UI router's matcher (`Router.matches`, `libs/ui/src/router/router.djinn`) **[exists]** handles `:id` and `*`;
  the server uses a compiled trie instead, built from the generated route table at start-up.
- `405 Method Not Allowed` with an `Allow` header when the path matches but the method does not.

### 7.2 Binding

| Source | Attribute | Default for |
|---|---|---|
| Route segment | `[Route]` | a scalar parameter named in the template |
| Query string | `[Query]` | other scalars, `T?`, `array<T>` of scalars |
| Body | `[Body]` | a struct or union parameter (at most one per action) |
| Header | `[Header("X-Name")]` | — |
| Form | `[Form]` | — (`application/x-www-form-urlencoded`, multipart **[later]**) |
| Context | none | `HttpContext*`, `Principal`, `CancellationToken` |

Missing required values and conversion failures produce a 400 that lists every bad field, not only the first.
Field defaults (`i32 page = 1;`) **[exists]** make a field optional.

### 7.3 Validation

Declared attributes in `std::web` read by `Validate.check<T>` (§5): `[Required]`, `[Length(min, max)]`,
`[Range(min, max)]`, `[Pattern("...")]` **[later]**, `[Email]`, plus a hook: a type that defines
`ValidationErrors validate()` gets it called after the attribute checks. Refinement types
(`struct Port : u16 where value > 0;`) **[exists]** already reject bad scalars during binding.

### 7.4 Results

- An action returns `R`, `task<R>`, or `task<R> throws(E)`.
- `R` a `union`: each variant must have `[Status]` (compile error otherwise). Payload fields marked `[Header]` become
  headers; one remaining payload is the body; several are serialized as an object with their names (needs named
  payloads, §9); none means an empty body.
- `R` a struct: 200 with the struct as body. `void`/`task<void>`: 204.
- `HttpResult` is the escape hatch (`HttpResult.file(...)`, `.redirect(...)`, `.stream(...)`).
- `throws(E)`: `E`'s variants map to statuses with `[Status]` the same way; any other failure is a 500 problem.
- Error bodies use RFC 9457 `application/problem+json` (`type`, `title`, `status`, `traceId`, `errors`).

### 7.5 Serialization

- `[Serializable]` on a struct or union makes it usable in bodies. It is a marker read by `$for`, not a code generator.
  Types without it are rejected at compile time when used as a body.
- Formats: JSON first (`std::web::json`: a writer plus a typed reader on top of the existing yyjson-based
  `std::util::Json` reader **[exists]**), XML **[later]**. Content negotiation by `Accept`; 406/415 when no format fits.
  `[Serializable(formats: Formats.JSON)]` restricts a type.
- Field attributes: `[Name("wire_name")]`, `[Ignore]`, `[Sensitive]` (ignored on output, redacted in logs; still read
  on input, which is what a password field needs), `[Format("...")]` for dates/durations **[later]**.
- Naming policy on the host: `camelCase` (default), `snake_case`, `PascalCase`, or as written.
- Unions: externally tagged by default (`{"Success": {...}}`); `[Tagged("kind")]` gives an internal tag. Endpoint
  response unions are not tagged: the status already identifies the variant.
- `optional<T>`: `null`/absent. `array<T>`: arrays. `map<str, V>`: objects. `Duration`: seconds as a number by default.
- Unknown JSON members are ignored by default; `[Strict]` on a type rejects them.

### 7.6 Authentication and authorization

- Every action requires an authenticated principal unless the controller or action has `[AllowUnauthenticated]`.
- Schemes are filters registered on the host: bearer JWT (needs HMAC-SHA256 / RS256, §9), API key, cookie
  **[later]**. The scheme sets `ctx.principal`.
- `[Authorize(roles: "admin")]`, `[Authorize(policy: "owner")]`, with policies as structs that the DI container builds.
- 401 when not authenticated (with `WWW-Authenticate`), 403 when authenticated but not allowed.

### 7.7 Throttling

- `[Throttle(count, per: Duration, by: ThrottleKey::ClientIp | User | ApiKey | Global)]` on a controller or action.
- Token bucket per key, in memory, bounded (LRU eviction). A distributed store is **[later]**.
- 429 with `Retry-After` (seconds) and `RateLimit-*` headers.
- Needs a monotonic clock in the std (§9).

### 7.8 OpenAPI

The generated route table plus `$for` over request/response types is enough to produce an OpenAPI 3.1 document at
compile time (`djinnc` emits it next to the binary, or the host serves it at `/openapi.json` in development). Every
`[Status]` variant, validation rule, `[Throttle]` 429 and auth 401/403 appears in it.

---

## 8. Security defaults

| Default | Value | Override |
|---|---|---|
| Authentication | required | `[AllowUnauthenticated]` |
| Max request body | 1 MiB | `[MaxBody(bytes)]`, host option |
| Header limits | 32 KiB total, 100 headers | host option |
| Timeouts | 30 s header read, 60 s body, 120 s keep-alive idle | host option |
| Error details | never sent; logged with the trace id | development mode only |
| `[Sensitive]` fields | redacted in logs, never written to responses | — |
| Response headers | `X-Content-Type-Options: nosniff`, no `Server` version | host option |
| Bind address | `127.0.0.1` unless configured | host option |
| CORS | off | `host.cors(...)` **[later]** |

TLS termination is expected at a reverse proxy until the std has a server-side TLS stack (§9).

---

## 9. Prerequisites and gaps found

What has to exist first, from a survey of the tree on 2026-12-09.

Language / compiler:

1. **Static reflection** (`$for`, `$if`, `value.$(f)`, `f.attribute<A>()`), §5. The main prerequisite.
2. **Attributes on union variants.** The parser has no hook for them and `VariantInfo.attrs` is always null
   (`djinnc/src/codegen/code_generator_reflection.djinn`). Needed for `[Status]`.
3. **Attributes on union payload fields** (`[Header("Retry-After")]`).
4. **Named union payloads with defaults** (`InvalidCredentials(Duration retry_after = ...)`): payloads are positional
   types only today (`union_variant` in `GRAMMAR.md`).
5. **Struct-typed constant attribute arguments** (`per: Duration.from_seconds(60)`): `from_seconds` is `constexpr`
   but an attribute field of struct type is untested. Fallback: `per_seconds: 60`.
6. **Enum-typed attribute arguments** (`HttpStatus::Ok`, `ThrottleKey::ClientIp`): allowed by the grammar, untested.
7. **Attribute targets are not enforced** for user attributes (every declared attribute is allowed everywhere);
   `[Status]` on a struct should be an error.
8. **Proc macros in the std.** A proc attribute must live in its own `.djlib` loaded with `--lib` and runs in the
   compiler's JIT. `std::web` therefore ships a companion `std_web_macros.djlib` built with the std, and the project
   system must load it automatically when `std::web` is imported. This affects `djinnc/LIBRARY.md`.

Std (items 9-15 were done right after this survey, see the table; 16-18 are still open):

| # | Item | State |
|---|---|---|
| 9 | HTTP/1.1 server: `std::net::HttpServer<H>`, `HttpHandler`, `HttpServerRequest`, `HttpServerResponse`, `HttpServerOptions` (`std/net/http_server.djinn`): keep-alive, pipelining, chunked bodies, `100-continue`, header/body/request-count limits, request and idle timeouts | **[exists]** |
| 10 | Socket: `Socket.open()` and `try_accept()` (no assert), `send_all`, `local_port` (port 0), `shutdown`; a call that fails at once no longer waits forever | **[exists]** |
| 11 | JSON: `JsonWriter` (`std/util/json_writer.djinn`), `Json.key_at`/`value_at` to walk objects | **[exists]** |
| 12 | XML: `xml_writer`, `xml_reader` pull parser without DTDs (`std/format/xml.djinn`) | **[exists]** |
| 13 | `HttpStatus` and `HttpStatuses.reason` (`std/net/http_status.djinn`), `Url` encode/decode/query (`std/net/url.djinn`) | **[exists]** |
| 14 | Clock: `Instant` (monotonic, microseconds), `Clock.unix_millis`, `Duration` comparisons and arithmetic (`std/sys/instant.djinn`) | **[exists]** |
| 15 | `Hash.hmac_sha256`, `SecureMemory.constant_time_equals` | **[exists]**; JWT itself and asymmetric signatures (RS256, ES256) are not done |
| 16 | IPv6 and kqueue (macOS) sockets; socket errors as `result` instead of `Debug.assert` in `Socket()`/`accept()` | open |
| 17 | Server TLS: none (client TLS goes through the OS HTTP stacks); terminate HTTPS at a reverse proxy | open |
| 18 | Concurrency: single event-loop thread; no mutex or channel in the std (atomics exist) | open |

---

## 10. Phases

| # | Phase | Delivers | State |
|---|---|---|---|
| 1 | HTTP server | `HttpStatus`, socket fixes (send-all, timeouts), `std::net::HttpServer` with limits, a monotonic clock | Done (IPv6, `result` socket errors open) |
| 2 | JSON writer | `JsonWriter` and object iteration in `std::util` (done); the typed reader driven by static reflection waits for phase 3 | Partly done |
| 3 | Static reflection | `$for`/`$if` over fields, methods and variants; variant and payload attributes; named payloads with defaults | Proposed |
| 4 | Controllers | `[Controller]` proc attribute, route table, binding, results, problem+json, `WebHost` | Proposed |
| 5 | Static DI | `[Services]`, lifetimes, scopes, compile-time graph checks | Proposed |
| 6 | Validation, auth, throttling | validation attributes, auth filter + JWT (needs HMAC), `[Throttle]` | Proposed |
| 7 | OpenAPI, XML bodies (the reader and writer exist), TLS, multi-threaded host | | Later |

Phases 1 and 2 are useful on their own and do not depend on the language work; phase 3 can run in parallel with them.

---

## 11. Open decisions

1. **Wire naming default:** camelCase (matches most JSON APIs and ASP.NET) or the field name as written.
2. **Union JSON shape** for request bodies: externally tagged (default proposed) or internally tagged.
3. **Controller lifetime:** scoped (proposed, like ASP.NET) or singleton by default.
4. **`$for` syntax:** `$for`/`$if` (consistent with macro `$for` and `$inspect`) or a keyword (`static for`).
5. **Where the generated OpenAPI goes:** an artifact of `djinnc build`, a route in development, or both.
6. **Module layout:** `std::net::HttpServer` + `std::web` (proposed), or everything under `std::web`.
