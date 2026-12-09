# Performance safeguards

The milestones below describe specific reference builds. Emulator timings and partial hardware runs do not establish a fixed frame rate across all twelve levels. The release caps active gameplay at 30 FPS and separates VBlank presentation from the fixed 11 ms simulation step.

| Milestone | Problem and change | Recorded evidence and constraint |
|---|---|---|
| 0.63.1 | Native ABGR8888 removed routine full-screen conversion and established the framebuffer baseline. | PSP-1004 reference measured about 29.19 FPS across the six comparable levels. Preserve native pixels and DMA/CPU ordering. |
| 0.64.3 | Stabilized asset lifetimes, prefetch and frame pacing. | Hardware completed nine levels before Video. Keep worker deadlines, cancellation and staging ownership. |
| 0.65 | GE renderer and EDRAM sprite atlas reduced CPU sprite composition. | Hardware reached Video. Keep batching, residency, pinning and ordered CPU/GE access. |
| 0.67 | Composed the world with clipped native kernels and correct layer order. | Hardware reached eleven levels. Preserve clipping, alpha and post-processing order. |
| 0.70 | Persistent scrolling cache reduced redraw work. | Consolidated scrolling reference. Historical ending had an allocation/materialization failure. Keep cache provenance and invalidation. |
| 0.73 | GE water pass with 64 KiB EDRAM scratch. | Hardware approved the effect and measured gains in both aquatic levels. Preserve its phase, border pixels and blending. |
| 0.79.1 | Moving RAM staging window and DMA transfers reduced scrolling spikes. | Hardware approved the change in a run reaching Snorkniv 2. Maintain circular-cache wrap, pitch, padding and adaptive dirty-region repair. |

| 1.1 | Milestone VIII — Compiler Optimization & Media Engine Offloading. | Physical PSP testing confirmed the 30 FPS gameplay target. Separate hardware measurements for the compiler and decoder are unavailable. |

PSP-1004 has two 480×272 ABGR8888 draw/display buffers with pitch 512, a 896 KiB gameplay atlas and 64 KiB water scratch in 2 MiB EDRAM. Handle GE completion separately from CPU pixel acquisition. Keep DMA fallback and the verified single-operation CPU paths. Each extra full-screen transfer costs bandwidth and synchronization.

Keep cold I/O, music preparation and PCM setup out of the ordinary frame path. Preserve retained scene textures and the resource lifetimes that allow the ending and credits to run with 32 MB RAM. When measuring a change, separate transient loading, CPU work, GE wait and presentation cadence. Prefer comparable traces on PSP hardware. Public builds disable logging; enable it only in a distinct development build. The [1.1 report](../PERFORMANCE_UPDATE_110.md) compares `-Os` and `-O2` and documents the [Media Engine backend](AUDIO.md).
