# Xiaomi Band 9 Pro 3.1.190 loader

The installer uses `owned.toml` and the shared Lua-owned PSRAM loader used by
Band 10 / Band 11. Stage 1, its mailbox and its patched parameter live inside a
retained Lua long-string payload. Stages 1/2 use owned heap allocations; the
Supervisor remains resident. The temporary owner is released after synchronous
exec, failure or page cancellation.

The former `bootstrap.toml` cave loader is removed. Exact reset code at
`0x0c080950` copies flash `0x2c0823b4..0x2c08d040` into
`0x200765c0..0x2008124c`. Thus stage 0 at `0x20080000`, its result word at
`0x20080040`, and stage 1 at `0x20080100` overwrote initialized firmware memory.
An unmapped gap in the earlier partial IDB did not establish free RAM.

N67 has a six-word `mallinfo`, heap bounds at +0x14/+0x18, and Umem extending
up to 0x3e000000. These are target parameters; the shared loader retains the
newer heap ABI defaults for Band 10 / Band 11. The package has one exact n67
firmware and checks instruction fingerprints plus Supervisor identity, without
relying on an NSH `getprop` command that this firmware does not provide.

Evidence: `EVID-STATIC-9190-BOOT-MEMORY-001.json`. Tests execute the exact reset
copy and the built ARM stages with modeled VFS/allocators/constructor handoff;
real cache maintenance leaves and ELF relocation run in Unicorn. The Lua test
also covers payload ownership, cancellation, CRC and error returns. These are
host/static evidence and do not establish physical cache/display behavior.

All symbol records retain their existing restricted/PENDING status. Physical
sleep/wake acceptance of the corrected loader is still required; the old
emulator evidence does not validate the replaced cave loader's safety.
