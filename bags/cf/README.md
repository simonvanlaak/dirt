# @dirt/cf

Use the same typed D1 and R2 values for the Worker and its release declaration. Pass `Cf.Resource.database()` to `Cf.Resource.open` and `Cf.Resource.artifacts()` to `Cf.Resource.url`. Plow wraps these constructors in `Platform.Resources`. The current profile supports one D1 binding (`DB`) and one R2 binding (`BUCKET`). The compiler emits their requirements from reachable Worker calls. Offline validation rejects mismatched declarations or adapter versions before contacting Cloudflare.

## Cloudflare Workers

`Cf.Provider.Worker` declares one Worker per stage with an existing D1 database, R2 bucket, plain-text variables, cron triggers, workers.dev exposure and an optional secret binding. Plow Dirt's first implementation is queryable with `dirt cat Infra.Plow.worker Infra.Plow.publish` in its workspace. Both the application and the release code live in that application's Dirt database.

1. Build with `dirt build dist --target cf-worker`. A native Dirt executable reads the two modules with `Cf.Provider.load("dist")` under `Fs`. The current limits are 1 MiB for JavaScript and 32 MiB for uncompressed WASM.
2. Call `Cf.Provider.check(worker, bundle)` for a local structural check. Keep secrets out of the Worker record and plain variables. Pass API credentials and the optional runtime secret separately.
3. Call `Cf.Provider.plan(worker, bundle, key, secret)` under `HttpClient`. This checks the configured D1 name and UUID and the R2 bucket, then fingerprints the current Worker deployments, schedules and subdomain settings. The plan exposes public configuration and module hashes. Keep its token private.
4. Review the plan, then call `Cf.Provider.apply(worker, bundle, key, secret, token)`. Apply reads the targets again and refuses a changed plan. It uploads both modules, preserves secret-text bindings, optionally updates the named secret, sets workers.dev exposure with previews disabled and replaces the Worker schedules.

The provider reads Cloudflare directly. The Dirt CLI journals releases in the application database. Each approved release uploads a version, even if the bytes match. It assumes exclusive management of the named Worker's ordinary bindings and schedules. Use one writer per target. The preflight check cannot prevent concurrent changes during publication. If a later API call fails, inspect the active deployment, review a new plan and reapply. There is no automatic rollback.

For initial setup, `Cf.Provider.provision(account, key, kind, name)` accepts `d1` or `r2` and creates one resource. Save the returned D1 UUID in environment configuration. Normal deployment never creates, replaces or deletes storage. Custom domains, DNS routes and account permissions remain external.

The implementation follows Cloudflare's [multipart format](https://developers.cloudflare.com/workers/configuration/multipart-upload-metadata/), [schedule replacement API](https://developers.cloudflare.com/api/resources/workers/subresources/scripts/subresources/schedules/methods/update/) and [subdomain API](https://developers.cloudflare.com/api/resources/workers/subresources/scripts/subresources/subdomain/methods/create/). Run `dirt test --only Test.Cf.selftest_cloudflare` in the bags database for offline provider tests.
