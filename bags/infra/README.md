# @dirt/infra

Define the desired resources for a deployment in the same Dirt database as the backend. A stack is a typed Dirt value. It can call application functions, share constants and participate in ordinary dependency queries. The local provider compiles into the application with the planner and the apply logic.

## Deployment plans

`Infra.Release.reference` identifies external resources. Use `Infra.Release.Resource` for managed resources and declare dependencies by key. `Infra.Release.review` orders the graph, rejects duplicate keys, cross-stage resources, missing dependencies and cycles, then binds the plan token to the ordered graph, target, artifact, desired state, observed state and provider approval.

Plow Dirt uses [@dirt/cf](../cf/README.md) to observe D1, R2 and a Worker. Inspect `Infra.Plow.graph`, `Infra.Plow.review` and `Infra.Entry.command` in Plow. The CLI calls the native application's `--infra` entry point. Plans are single-line JSON with stage, identity, artifact, desired, previous and token fields. Artifact, desired and token are 64-character digests. Apply must repeat discovery and refuse a stale token.

`dirt infra history staging` reads up to 100 recent events from this database. `dirt infra status staging` compares a fresh plan with the last successful observation. A pending stage blocks further applies in the same database. Inspect the provider and ensure the writer has stopped before using `dirt infra recover staging <original-token>`. Recovery records abandonment and clears the pending operation without changing remote resources. Re-plan before retrying. `dirt infra promote production <production-token>` requires a matching successful staging artifact in this database. Serialize separate databases externally.

## Try the local file provider in an empty directory

Set `DIRT_BAGS_DIR` to the absolute path of the **bags** directory containing `infra/dirt_infra.bag`. The package is available locally. Start in an empty directory and run the commands in the same session.

```sh
dirt init
dirt switch example
dirt bag add @dirt/infra
dirt tee-batch --msg 'Share definitions between backend and deployment' <<'DIRT'
fn Backend.greeting() -> String { "hello from Dirt" }
fn Backend.route() -> String { Infra.path("dev", "config") }
fn Deploy.stack() -> Infra.Model.Stack {
    let config = Infra.protected(Infra.file("config", Backend.greeting(), "Backend.greeting"));
    let route = Infra.after(Infra.file("route", Backend.route(), "Backend.route"), "config");
    Infra.add(Infra.add(Infra.stack("dev"), route), config)
}
fn main() -> u64 {
    provide { RealArgs, RealIo } {
        if Args.arg(1) == "greet" { if Io.println(Backend.greeting()) { 0 } else { 1 } }
        else { Infra.local(Deploy.stack(), "managed") }
    }
}
host_test Rt.declarations() {
    provide { RealIo, MemFs } {
        match Infra.plan(Deploy.stack()) {
            Ok(p) => if p.steps.len() == 2 && Backend.greeting() != "" && Backend.route() == "dev.config" { 0 } else { 1 },
            Err(_) => 1,
        }
    }
}
DIRT
dirt check --gates
dirt test
dirt deps Deploy.stack --transitive
dirt merge
dirt build --out app
mkdir -m 700 managed
./app greet
./app plan
```

The dependency query shows calls from `Deploy.stack` to both backend functions. The plan orders `config` before `route` even though the stack adds `route` first. Review the target directory, stage, steps, dependencies and hashes. Copy the full top-level `token` from the reviewed plan.

```sh
./app apply '<reviewed-token>'
./app plan
```

The first apply writes `managed/dev.config` containing `hello from Dirt` and `managed/dev.route` containing `dev.config`. Both steps should now say `keep`. For a drift example, edit `managed/dev.route` and run `./app plan` again. The route should say `update` with `drift` set. Review the new token before applying.

## Add a stack to an existing backend

On a working branch, add the bag and define a function such as `Deploy.stack` alongside the backend. Keep the existing entry point. Dispatch the deployment commands explicitly, or call `Infra.plan(stack)` and `Infra.apply(stack, token)` inside `provide { ScopedFs(dir) }`. Both return a `Result` with an `Infra.Model.Error` on failure. Use `MemFs` for tests. The convenience entry point `Infra.local(stack, dir)` reads arguments 1 and 2, emits JSON for a plan and returns an exit code.

- Use `Infra.stack(stage)`, `Infra.file(key, content, origin)` and `Infra.add(stack, file)`. Stage and key each allow 1–64 characters from `[a-z0-9_-]`. Each stack supports up to 128 declarations. Each file has the path `<stage>.<key>`.
- Give each file a public origin label. The code calls are queryable by Dirt. The origin labels and resource dependencies are supplied by the author. Changing a label or dependency without changing the bytes produces a `record` step so the change is visible without rewriting the file.
- Use `Infra.after(file, key)` for ordering. The planner rejects missing dependencies, cycles and duplicate identities. It refuses to adopt existing unmanaged files.
- Use `Infra.protected(file)` to prevent removal. Updates are still possible. To remove protection, apply the unprotected declaration first. To delete a file, replace the declaration with `Infra.retire(key)`, review and apply, then remove the retirement declaration. Omitting a managed file fails planning. Deletions run in reverse prior order and refuse files with unexpected contents.

## State and recovery

The application's `dirt.db` stores the definitions. Each target directory holds its own runtime state. A plan compares desired contents, the prior committed hashes and the observed files. The token binds the logical stage, prior state, revision and ordered steps including observed and desired hashes. It does **not** authenticate the caller or identify the physical directory. Confirm the directory separately. A stale token requires a fresh review.

Before writing resources, apply saves `.infra-<stage>.pending`. It rechecks each file, skips completed writes, verifies the final contents, then renames the journal to `.infra-<stage>.state`. An all-`keep` apply leaves state unchanged. A failure can leave some files updated.

To resume, keep the same target, stack and inputs. Correct the failed operation, run `plan` again and check that the token matches the approved plan. Retry with that token. `PendingPlan` means the previous plan still needs resolution. For `ConcurrentChange`, inspect the live file and preserve any external edits before restoring the reviewed before or desired contents. Do not discard the journal to bypass a conflict.

Use a private directory with one writer and trusted regular UTF-8 files. Reserve `.write-*` and `.infra-*` for the provider. Avoid symlinks and secrets. State includes metadata and unkeyed hashes. There is no cross-process locking, power-loss durability guarantee or automatic rollback.

## Build the package from the standard bags database

From the directory containing the standard bags `dirt.db`, pass an existing output directory. Publishing assigns a new local package version.

```sh
dirt test --only Test.Bags.selftest_infra
dirt bag publish dirt.db main @dirt/infra Infra "$DIRT_BAGS_DIR/infra/dirt_infra.bag"
```

Verify the package by importing it in a new database, checking `dirt bag list` and running the example above. In Dirt 0.198.0, `dirt bag audit` accepts a bundle produced by `dirt remote bundle`. It rejects the published bag format.
