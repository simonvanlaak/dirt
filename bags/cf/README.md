# @dirt/cf

A Worker declares zero or more `Cf.Provider.Database` and `Cf.Provider.Bucket` values in `databases` and `buckets`. Each database carries a typed `ref`, a name and a UUID. Each bucket carries a typed `ref` and its name. Share the references with the runtime calls `Cf.Resource.open` and `Cf.Resource.url`. The built-in constructors `Cf.Resource.database()` and `Cf.Resource.artifacts()` select DB and BUCKET.

For additional bindings, use constant-returning functions named `Bindings.D1.NAME` or `Bindings.R2.NAME`. Match the suffix to the binding exactly. Use uppercase letters, digits and underscores. For example, define the following in the application database.

```dirt
fn Bindings.D1.AUDIT()->Cf.Resource.D1 { Cf.Resource.D1{binding:"AUDIT"} }
fn Bindings.R2.FILES()->Cf.Resource.R2 { Cf.Resource.R2{binding:"FILES"} }
```

Use `Bindings.D1.AUDIT()` in both the Worker call and the provider record. The compiler scans reachable function names for the manifest. It cannot infer names computed at runtime. The provider verifies the exact binding sets, checks for name collisions with variables and secrets, and observes each remote resource before publishing. The generated bridge enforces the manifest at runtime and tracks transaction state per D1 handle. The compiler and bag must agree on the v2 ABI.

## Cloudflare Workers

`Cf.Provider.Worker` declares one Worker per stage with references to existing D1 databases and R2 buckets, plain-text variables, cron triggers, workers.dev exposure and an optional secret binding. Plow Dirt's first implementation is queryable with `dirt cat Infra.Plow.worker Infra.Plow.publish` in its workspace. Both the application and the release code live in that application's Dirt database.

1. Build with `dirt build dist --target cf-worker`. A native Dirt executable reads the two modules with `Cf.Provider.load("dist")` under `Fs`. The current limits are 1 MiB for JavaScript and 32 MiB for uncompressed WASM.
2. Call `Cf.Provider.check(worker, bundle)` for a local structural check. Keep secrets out of the Worker record and plain variables. Pass API credentials and the optional runtime secret separately.
3. Call `Cf.Provider.plan(worker, bundle, key, secret)` under `HttpClient`. This checks the configured D1 name and UUID and the R2 bucket, then fingerprints the current Worker deployments, schedules and subdomain settings. The plan exposes public configuration and module hashes. Keep its token private.
4. Review the plan, then call `Cf.Provider.apply(worker, bundle, key, secret, token)`. Apply reads the targets again and refuses a changed plan. It uploads both modules, preserves secret-text bindings, optionally updates the named secret, sets workers.dev exposure with previews disabled and replaces the Worker schedules.

The provider reads Cloudflare directly. The Dirt CLI journals releases in the application database. Each approved release uploads a version, even if the bytes match. It assumes exclusive management of the named Worker's ordinary bindings and schedules. Use one writer per target. The preflight check cannot prevent concurrent changes during publication. If a later API call fails, inspect the active deployment, review a new plan and reapply. There is no automatic rollback.

For initial setup, `Cf.Provider.provision(account, key, kind, name)` accepts `d1` or `r2` and creates one resource. Save the returned D1 UUID in environment configuration. Normal deployment never creates, replaces or deletes storage. Custom domains, DNS routes and account permissions remain external.

The implementation follows Cloudflare's [multipart format](https://developers.cloudflare.com/workers/configuration/multipart-upload-metadata/), [schedule replacement API](https://developers.cloudflare.com/api/resources/workers/subresources/scripts/subresources/schedules/methods/update/) and [subdomain API](https://developers.cloudflare.com/api/resources/workers/subresources/scripts/subresources/subdomain/methods/create/). Run `dirt test --only Test.Cf.selftest_cloudflare` in the bags database for offline provider tests.

## Worker observability

Set the required Worker field `observability` to `Cf.Provider.unmanaged()`
to omit the metadata, or supply a policy such as
`Some(Cf.Provider.Observability{logs_percent:100,traces_percent:5,invocation_logs:false,persist:true})`.
Use whole percentages from 0 to 100. Zero disables a signal. Persistence
applies to both. The provider requests query string redaction for every
managed policy. The Worker record is part of the approval token, so changing
any of these values requires a fresh plan. As with other script metadata,
the remote snapshot tracks deployments.

For explicit fetch and scheduled logs, replace the loaded bundle's JavaScript
with `Cf.Host.observed(db,bucket)` using the manifest's binding lists and use that bundle for check,
plan, and apply. The provider accepts the exact generated host or its exact
instrumented form. The wrapper logs the operation, phase, response status
and elapsed milliseconds. It replaces uncaught exceptions with a fixed
message. Consider what automatic invocation logs and traces collect before
enabling them for routes that carry sensitive data.
