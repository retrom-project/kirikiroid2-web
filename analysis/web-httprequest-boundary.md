# Web offline-safe `httprequest.dll` boundary

## Scope and evidence (2026-12-17)

Kirikiroid2 1.3.9 mobile reference binaries do not ship Windows WinHTTP
`httprequest.dll`. Desktop KiriKiri2/Z games that link `httprequest.dll` (for
example, optional online patch-check prompts) expect the `HttpRequest` TJS
class to be registered after `Plugins.link("httprequest.dll")`.

The supplemental Windows PE32 `httprequest.dll` analyzed via `mcp__idalib__*`
has SHA-256
`c1029ac481c4790dc34a402265dc17c5f0984fbfc08ce7dcfa89b424cbde14f6`.

| Function / component | Address |
|---|---|
| `HttpRequest` NCB class registration | `0x10009A00` |
| `HttpRequest` factory (`Window` check, `InvalidObject`) | `0x1000BFC0` |
| `open` / `setRequestHeader` | `0x1000CA50` / `0x1000D050` |
| `send` / `sendSync` / `sendStorage` / `sendStorageSync` | `0x1000CC50` / `0x1000CDF0` / `0x1000CCC0` / `0x1000CD40` |
| `send` core (`already running` / `not open` checks) | `0x1000AC10` |
| `onReadyStateChange` event dispatch via `TVPPostEvent` | `0x1000C900` |
| `status` / `statusText` getters | `0x1000C750` / `0x1000C760` |
| `encodeBase64` / `decodeBase64` | `0x1000B630` / `0x1000B290` |

## Web platform boundary

In the browser sandbox (`EMSCRIPTEN`), `cpp/plugins/HttpRequestWeb.cpp` exposes
the exact `HttpRequest` class surface (`UNINITIALIZED`..`LOADED`, `open`,
`setRequestHeader`, `send`, `sendSync`, `sendStorage`, `sendStorageSync`,
`abort`, `getAllResponseHeaders`, `getResponseHeader`, `getResponseText`,
`readyState`, `response`, `responseData`, `status`, `statusText`, `contentType`,
`contentTypeEncoding`, `contentLength`, `encodeBase64`, `decodeBase64`) and
transitions requests offline to `LOADED (4)` with `status = 0`, posting
`onReadyStateChange(4)` via `TVPPostEvent` so caller scripts handle offline
failure gracefully without crashing or issuing arbitrary cross-origin network
requests.
