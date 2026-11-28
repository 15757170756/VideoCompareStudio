# DeepSeek Harness — Local Development Workflow

## 1. Working model

Harness is the primary local coding agent. It must operate on this repository, use the installed Windows toolchain, and prove changes through build/test output. Chat responses are not a substitute for modified source files or successful test runs.

## 2. Model routing to save cost

- Default: DeepSeek V4.1 Flash (or the currently configured low-cost coding model) for scoped implementation, tests and routine compile fixes.
- Escalate: DeepSeek V4 Pro or a stronger reasoning model for a reproducible concurrency, timestamp, D3D11, FFmpeg API or color-science problem.
- Use a separate reviewer only for high-risk changes. Do not run several agents that all read and rewrite the same files.
- Before escalation, provide a minimal reproduction, exact build/log output, relevant source paths and what has already been tried.

Model names and provider availability can change. Confirm the model ID exposed by the user's configured Harness endpoint; do not invent a model ID.

## 3. Token-efficient context policy

At the start of a new session, read only:
1. `AGENTS.md`;
2. `PROJECT_STATUS.md`;
3. the active task in `TASKS.md`;
4. the relevant design document(s);
5. the source files directly related to that task.

Do not dump the entire repository into context. Use targeted search (`rg`) and read only the relevant ranges. Avoid repeating complete source files in chat. Summarize findings in durable Markdown files.

At the end of each task:
- update `PROJECT_STATUS.md`, `TASKS.md` and `BUGS.md`;
- add/adjust tests;
- run the narrow test, then the full test suite when feasible;
- run a Release build;
- record commands, exit codes and concise relevant logs;
- create a Git commit if the repository is under Git and the working tree is in a known state.

## 4. Safe implementation loop

1. Inspect current code and confirm the task's actual scope.
2. State a short implementation plan and likely files.
3. Make the smallest coherent change.
4. Compile immediately.
5. Add a regression test for the bug/behavior.
6. Run targeted tests and full CTest.
7. Run a manual test for UI, D3D11, media timing or HDR behavior that cannot be unit tested.
8. Update durable project state.

If the same defect survives three attempts, stop speculative editing. Capture the compiler/runtime output and escalate with a focused question.

## 5. Git baseline

Before major changes, ensure the current 0.3.1 source is preserved. If there is no Git repository, ask the user whether to initialize one or clearly explain the backup approach. Do not silently overwrite the only copy of the baseline.

Suggested first commit message after user approval:

`baseline: import VideoCompare Studio 0.3.1 Phase 3 A/B Flicker`

## 6. Build commands

Run from the repository root in a Visual Studio 2022 x64 Developer PowerShell:

```powershell
./scripts/doctor.ps1
./scripts/configure.ps1 -Qt6Dir $env:Qt6_DIR -FfmpegRoot $env:FFMPEG_ROOT
./scripts/build.ps1 -Configuration Release
```

Equivalent direct commands:

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 `
  -DQt6_DIR="$env:Qt6_DIR" `
  -DFFMPEG_ROOT="$env:FFMPEG_ROOT" `
  -DBUILD_TESTING=ON
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

Required environment:
- Visual Studio 2022 C++ desktop workload and Windows SDK;
- CMake 3.24 or newer;
- Qt 6 MSVC 2022 x64 with Widgets and Concurrent;
- FFmpeg x64 development package with headers, import libraries and runtime DLLs;
- compatible FFmpeg headers and libraries from the same build/version.

## 7. Do not do these things

- Do not rewrite the application architecture before the baseline builds.
- Do not mark UI placeholders as implemented functionality.
- Do not remove source bit depth or color metadata to make a preview easier.
- Do not use average FPS for VFR frame mapping.
- Do not silently use proxy frames for technical comparison.
- Do not claim HDR10+/Dolby Vision/HDR Vivid support from metadata detection alone.
- Do not call a build “passed” unless the command actually ran and exited successfully.
- Do not run parallel agents on the same source files without explicit ownership boundaries.
