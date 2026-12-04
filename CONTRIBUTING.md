# Contributing to Alex OS

Thanks for helping build Alex OS. The workflow is deliberately stepwise:

1. **Fork and branch.** Work on a branch in your fork; open a pull request
   against `main` when ready.
2. **One small change at a time.** Small, single-purpose commits with a
   clear message beat large drops. If a change touches the kernel and the
   GUI, split it.
3. **Never break userspace.** Existing programs and on-disk formats keep
   working, or the change does not land. Compatibility regressions are
   release blockers.
4. **Verify before you claim.** Say how you tested: which build, which
   regression script, QEMU or KVM. Acceptance for closing work is a KVM
   run on real host hardware (see `BUILDING.md`); a TCG-only pass is a
   preliminary result, not a verdict.
5. **Distinguish verified from shipped.** Code that runs on a test image
   is not automatically part of the install image — say which one your
   change affects.
6. **No secrets, ever.** No private keys, tokens, or credentials in
   commits. Signing keys are generated locally (see `BUILDING.md`).

Progress documents (`PROGRESS.md`, the README snapshot) are synced from
the maintainer's working tree; expect them to be refreshed rather than
hand-edited in PRs.
