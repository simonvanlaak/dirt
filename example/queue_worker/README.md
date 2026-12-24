# Background Queue & Cron Worker Example

Demonstrates Dirt's durable SQLite job queue (`RealQueue`), deterministic in-memory test layer (`MemQueue`), cron-in-code registration, and `Ops` observability, paired with Z3-proved retry/backoff laws:

- **Z3-Proved Laws:**
  - `Worker.exhausted_never_retries`: once `attempts == max_attempts`, retries stop.
  - `Worker.backoff_capped`: backoff never exceeds `60000` ms.
  - `Worker.backoff_nonzero`: backoff is always at least `1000` ms.
- **Swappable Effect Layers:** `Worker.process_cycle` runs unchanged under both `MemQueue` and `RealQueue`.

## Build & Run

```bash
dirt example/queue_worker/queue_worker.dirt /tmp/queue_worker.bin && /tmp/queue_worker.bin
```
