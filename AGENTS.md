# Machine development

This repository holds Additive (`additive`), a synth at the repository root. Read README.md first. Use the
[Open-XY SDK](https://github.com/etcetc000/open-xy) on `staging`, normally beside this repository as `../open-xy`.

- The machine is exported from its author's engine source (`SOURCE.txt`). Don't hand-edit `engines/`, `screen/` or
  `tests/`: a change there belongs upstream, then a new export. `tests/sound.cpp` must keep passing.
- Read the [machine API](https://github.com/etcetc000/open-xy/blob/staging/docs/api.md) and the
  [UX conventions](https://github.com/etcetc000/open-xy/blob/staging/docs/ux.md). Four controls keep the stock header.
  The screen is greys only.
- Contributor code has no assembly, raw firmware addresses, OS headers or platform conditionals. Audio callbacks don't
  allocate, block, log, do I/O or call graphics.
- Check with `python ../open-xy/sdk.py test --machine .`. Host CPU estimates are not hardware measurements.
- Keep QA.md in step with the machine. A catalog release needs a hardware CPU readout of the exact tagged commit
  ([profiling](https://github.com/etcetc000/open-xy/blob/staging/docs/profiling.md)): copy the complete `cpu` member
  from `sdk.py profile report` into the entry, with both `block_percent` and `peak_percent`. The catalog PR changes only
  `catalog/machines.json`.

Keep generated outputs outside this repository. Firmware, stock content and firmware-containing packages stay outside
every checkout. Device operations need an explicit instruction from the user.
