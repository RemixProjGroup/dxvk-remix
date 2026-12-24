---
name: shader-compile-time
description: Measure and minimize cold shader pipeline compile time for any change that touches runtime or NUMOS shaders (src/dxvk/shaders/rtx, submodules/numos shaders, shader variants, build flags such as spirv-opt passes). Reports per-pipeline cold driver compile time, SPIR-V size, GPU cost and image equality against the base branch. Use before opening a PR that modifies shaders, and whenever a startup prewarm or "Compiling shaders" wait looks long.
---

# shader-compile-time

Players compile every pipeline cold on first start and after each driver or runtime update.
A shader change is not done until its compile time is measured and as low as it can go without costing quality or frame time.

## Measure (base branch vs your branch)

1. Build both trees (rtx-build skill). Keep the generated .spv files (`<build dir>/src/dxvk/rtx_shaders`).
2. Run `python scripts/measure_shader_compile.py --base <base build dir> --new <your build dir>`. For every compute and ray tracing pipeline it:
   - creates the pipeline with an empty VkPipelineCache and the driver's disk cache off, in a fresh process, 3 times, and takes the median. A changed pipeline is compiled side by side with its base. A run counts the wall time or the processor time of the compile, whichever is shorter. The JSON also has the wall times (`wallRuns`);
   - records the SPIR-V size and instruction count after spirv-opt, and before it when the build kept `<name>.slangc.bin`;
   - prints a table with base, new and the change, sorted by the worst pipeline, and writes the same data as JSON;
   - exits 1 when a budget below is breached, 2 on a usage or driver error, and 0 otherwise.
3. GPU cost: time the changed passes with the GPU profiler zones at a fixed scene. Use the same scene, resolution and preset as the base, and report ms per frame.
4. Image: capture the same frames on base and new, and diff them. "Unchanged" means mean |diff| < 0.5/255 and no structured differences by eye. Otherwise, describe the change and why it is intended.

### Script options

| Option | Default | Meaning |
|---|---|---|
| `--base DIR` | none | Base build dir, or a directory of `.spv` files. Without it only the absolute budget is checked. |
| `--new DIR` | required | The build dir or `.spv` directory to check. |
| `--runs N` | 3 | Cold compiles per pipeline. The median is kept. |
| `--filter GLOB` | all | Only pipelines whose name matches (repeatable), e.g. `--filter "composite*"`. |
| `--all` | off | Also measure new pipelines whose `.spv` is byte-identical to the base's. By default they reuse the base's time. |
| `--icd FILE` | system | Vulkan driver manifest to use, e.g. Mesa lavapipe's `lvp_icd.json` (`lvp_icd.x86_64.json` before Mesa 25) on a CI runner without a GPU. Lavapipe's times are a proxy, not NVIDIA's. |
| `--timeout S` | 1800 | Seconds before one compile counts as failed. |
| `--payload BYTES` | 256 | Ray payload size declared for ray tracing pipeline libraries. |
| `--json FILE` | `shader_compile_times.json` | Where the results go. |
| `--budget-seconds S` | 30 | Largest cold compile time of one pipeline. 0 turns the check off (use it, or a scaled value, on lavapipe). |
| `--max-regress-pct P` / `--max-regress-seconds S` | 20 / 2 | Allowed increase per pipeline over base, whichever is larger. |
| `--time-limit-minutes M` | 0 (off) | Start no compile after M minutes; needs `--base`. Measures only pipelines whose code changed, not those that differ only in constants, offsets or names. The most grown one of each shader family goes first. Each is compiled once, and `--runs` times when it is close to a limit. The report counts what was left out, and a left-out pipeline with over 5 % more instructions fails the check. The total covers only pipelines that both builds have. |
| `--jobs N` | 1 | With `--time-limit-minutes`: pipelines measured at once, each as a base and a new compile side by side. On lavapipe one compile can take 7 GB of memory, so count on 14 GB per job. |
| `--max-total-pct P` | 10 | Allowed increase of the sum over all pipelines (the prewarm proxy), or `--max-regress-seconds`, whichever is larger. |

`MEASURE_SHADER_COMPILE_DEVICE=<index>` picks another Vulkan device than the first. Ray tracing shaders are compiled one module at a time (ray generation as a pipeline, other stages as pipeline libraries), so their numbers are per module, not per linked pipeline. Vertex and fragment shaders are skipped.

A driver without shader execution reordering or opacity micromaps, such as lavapipe, cannot compile the shaders that need them. The report counts them, and one with over 5 % more instructions than its base fails the check. Measure those on an RTX GPU.

Run it with no game or other GPU-heavy job running, so the times are not skewed. The processor time leaves out the wait for a busy processor, but its runs still lie a few seconds apart for a long pipeline. Compare the runs of base and new in pairs: each round compiles one of each at the same time, and both lists have the same order. On Linux the script needs the system Vulkan loader. Do not run it inside a sandbox that hides the GPU.

## Budgets

- No pipeline over **30 s** cold on the reference machine (RTX 5080 Linux, or state the GPU).
- No pipeline more than **+20 % or +2 s** slower to compile than base, whichever is larger, unless the PR explains why.
- Total prewarm time does not grow more than **+10 % or +2 s**, whichever is larger.
- GPU cost: no measurable regression (> 0.05 ms at 1080p), unless the change is a deliberate quality feature that says so.

## If a pipeline is slow: what to try

- Stop unrolling big loops: `[unroll]` on a loop whose body is large makes the driver copy the body, even when spirv-opt leaves the loop alone. Leave such loops without a hint (or `[loop]`), and keep `[unroll]` for small bodies, especially ones that index a local array.
- Do not inline large call trees into one entry point more than once. Slang inlines every call, so each call site of a big function is a full copy. Call it once, in a loop over the cases (see `compositeResult` in `composite.comp.slang`), or split the heavy work into its own compute pass, so the big shader stays small and compiles in parallel.
- Keep such a loop small. Only the copies that matter go in; work that sets up the loop (a split into cases, other passes) stays before it. In `compositeResult` the PSR split inside the layer loop made the driver use all 255 registers and the pass about 25 % slower, while the same loop without it kept dev's 168 registers and ran faster than dev. Check the register count: `VK_KHR_pipeline_executable_properties` reports it, and on NVIDIA it does not change the pipeline cache key.
- Prefer specialization constants or separate variants (docs/ShaderVariants.md) over one shader with every path. Debug-only code goes into a variant that only its debug view binds, so the startup prewarm does not compile it.
- Check what spirv-opt passes do to the size (`--inline-entry-points-exhaustive` can multiply it).
- Big local arrays and dynamic indexing into them are expensive. Use shared memory or restructure the code.
- After each change, re-measure all four numbers. Keep the variant with the lowest compile time that keeps quality and GPU cost.

## Report (commit message and PR)

A table of the pipelines whose compile time changed by more than 1 s:

| Pipeline | base | new |
|---|---|---|

Also include SPIR-V size, GPU ms and the image check. Add a changelog entry when the change is measurable.
