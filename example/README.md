# Dirt Examples

All examples are self-contained, comment-free Dirt programs with Z3-proved laws and explicit capability boundaries (`needs` / `provide`).

| Example | Path | Z3 Laws | Capabilities |
|---|---|---|---|
| Double-Entry Ledger | [example/ledger/ledger.dirt](ledger/ledger.dirt) | Conservation of funds, non-negative debit, idempotency, zero-noop | `Clock`, `LedgerStore` |
| HTTP & WebSocket Router | [example/http_ws/http_ws.dirt](http_ws/http_ws.dirt) | Health 200, valid HTTP status range, WS upgrade requires GET | `Http`, `Ops` |
| Multi-Tenant DB Service | [example/db_service/db_service.dirt](db_service/db_service.dirt) | Unfiltered delete forbidden, tenant required, limit bounded `[1, 1000]` | `DbPool` |
| Queue & Cron Worker | [example/queue_worker/queue_worker.dirt](queue_worker/queue_worker.dirt) | Exhausted retries stop, backoff bounded `[1000, 60000]` ms | `Queue` (`RealQueue` & `MemQueue`), `Ops` |
| Standalone WASM32 Bucket | [example/wasm/wasm.dirt](wasm/wasm.dirt) | Refill capped, consume never underflows, zero-cost noop | Pure (zero effects) |
| Web UI (`@dirt/ui` WASM32) | [example/web_ui/web_ui.dirt](web_ui/web_ui.dirt) | 11 `@dirt/ui` state/bounds laws + progress clamping (`<= 100`) | Pure WASM32 + `UiDom` (`UiMemDom`) |
