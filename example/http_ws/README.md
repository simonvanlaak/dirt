# HTTP & WebSocket Router Example

Demonstrates Dirt's pure HTTP/WS routing logic verified by Z3 alongside explicit `Http` and `Ops` capabilities:

- **Z3-Proved Laws:**
  - `Router.health_always_200`: `GET /health` always returns `200`.
  - `Router.status_valid_range`: every routed response code is in `[100, 599]`.
  - `Router.ws_upgrade_requires_get`: non-`GET` requests can never trigger a WebSocket upgrade.
- **Explicit Capabilities (`needs` / `provide`):** `Server.handle_req` requires `{ Ops }` (structured JSON logging, W3C `traceparent` spans, metrics); `Server.serve_once` requires `{ Http, Ops }`.

## Build & Run

```bash
dirt example/http_ws/http_ws.dirt /tmp/http_ws.bin && /tmp/http_ws.bin
```
