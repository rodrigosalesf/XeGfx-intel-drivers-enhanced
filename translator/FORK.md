# Fork note

This translator is a modified copy of metal2vulkan by Anees Iqbal, https://github.com/steelbrain/metal2vulkan,
licensed LGPL-3.0-or-later (see LICENSE and COPYING in this folder). Attribution is kept in `Cargo.toml` (`authors`)
and in the top-level NOTICE.

What changed: the crate is built here as the Metal-to-Vulkan translator of the NullMoth NVIDIA Metal driver, with the
changes that driver needs. The modifications are released under the same licence. The crate is not published
(`publish = false`) and its repository and homepage point at this project, so it does not read as the upstream crate.

The upstream commit this copy started from is not recorded here; add it when it is known.

## Public validation inputs

The 38 synthetic LLVM IR files listed in
[UPSTREAM.sha256](translator/validation/fixtures/public/UPSTREAM.sha256) are
unmodified public test inputs from Anees Iqbal's
[metal2vulkan validation crate at ca078701](https://github.com/steelbrain/metal2vulkan/tree/ca0787012b3afa603bcf5f75b08907e6dd84abf9/crates/metal2vulkan-validation/fixtures/public).
We use the LGPL-3.0-or-later option in this fork. Verify those bytes with
`shasum -a 256 -c UPSTREAM.sha256` in the directory containing the manifest.
The revision identifies the additional fixtures only.
