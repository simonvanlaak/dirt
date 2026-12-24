# Double-Entry Ledger (Dirt Golden Path Example)

End-to-end verified double-entry ledger demonstrating Dirt's core axioms:
- **Z3-Proved Laws:** Conservation of funds (`Ledger.conservation_of_funds`), non-negative bounds (`Ledger.non_negative_debit`), idempotent replay (`Ledger.idempotent_transfer`), and zero-transfer identity (`Ledger.zero_transfer_noop`).
- **Explicit Capabilities (`needs` / `provide`):** Pure `Ledger.*` arithmetic core isolated from `Clock` and `LedgerStore` effects.
- **Namespace Budgets:** Passes strict structural & dependency budgets (`max_defs`, `max_depth`, `max_tokens`, `max_cone`, `max_effect_ratio`).
- **Standalone Native Build:**

```bash
dirt example/ledger/ledger.dirt /tmp/ledger.bin && /tmp/ledger.bin
```
