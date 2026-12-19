# ui_demo

Example of a page a module shows through the Manager (ADR-CAN-010). It uses only the Supervisor
service table and the SDK's `CANOPUS_MODULE_ENTRY`, so the one
source builds for all five targets. It is a target module, not a portable one: a portable ELF registers
through the Canopus loader's `ctx` constructor argument, which the stock Band 10 Pro loader never passes.

```c
canopus_ui_set_localized_entry(ctx, &entry, STR_ENTRY_LABEL); // activate
ctx->ui->set_entry(ctx, NULL);                                // deactivate
```

The CLI generates `canopus_strings.h` from the matching keys in the four `i18n/` TOML files
and packages the translations separately from the ELF. `TR(ctx, KEY)` looks up `STR_KEY`
with `canopus_i18n_tr` and displays the key if the Supervisor returns an empty string.
The Manager resolves `ENTRY_LABEL` in its current language when it opens or refreshes the
module detail page. Keep it within 23 UTF-8 bytes in every locale. Older Supervisors and
missing, empty or oversized translations use the English fallback in `entry.label`.

In Simplified Chinese, the module's detail page in the Manager offers **打开界面** while it runs.
Opening it calls `on_open`, which builds the first tree into the `ui` context the Supervisor
hands over and commits it. The page has two levels:

| Level | Content |
|---|---|
| 1 | status row (clicks), switch row, "点击" (adds one), "详情页" |
| 2 | a text, the click count, "返回" |

The title's back reaches `on_back` first (on both Band 10 Pro and Band 11), which pops from level 2 to
level 1 and only closes the page from level 1. The module writes
`ui_probe.txt` (appending `<what> <route>/<clicks>/<switch>` lines: open, toggle, add, detail, back, pop, close) into its private directory for the emulator harness.

```bash
canopus build   --manifest modules/examples/ui-demo/Canopus.toml
canopus package --manifest modules/examples/ui-demo/Canopus.toml
```
