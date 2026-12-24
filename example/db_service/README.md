# Multi-Tenant Database Service Example

Demonstrates Dirt's `DbPool` effect (connection pooling, idempotent migrations, scoped transactions) guarded by Z3-proved tenant safety laws:

- **Z3-Proved Laws:**
  - `TenantDb.unfiltered_delete_forbidden`: deletes without a `WHERE` clause are statically rejected.
  - `TenantDb.missing_tenant_forbidden`: deletes without a tenant predicate are statically rejected.
  - `TenantDb.limit_bounded`: query limits are always clamped to `[1, 1000]`.
- **Explicit Capabilities:** `TenantDb.run_service` requires `{ DbPool }`, keeping SQLite/Postgres I/O strictly out of the pure policy core.

## Build & Run

```bash
dirt example/db_service/db_service.dirt /tmp/db_service.bin && /tmp/db_service.bin
```
