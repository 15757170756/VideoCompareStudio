# Start Here — DeepSeek Harness

Open this folder as the project root in DeepSeek Harness. The first objective is to make the existing 0.3.1 baseline build and run on this Windows machine, not to rewrite it or implement every future feature in one pass.

## First prompt to send to Harness

```text
You are the lead C++ engineer for VideoCompare Studio. Work directly in this repository.

Before changing code, read these files in order:
1. AGENTS.md
2. PROJECT_STATUS.md
3. TASKS.md
4. BUGS.md
5. DECISIONS.md
6. docs/architecture.md
7. docs/sync_engine.md
8. docs/ui_design.md
9. docs/hdr_pipeline.md
10. docs/harness_workflow.md

This is the existing VideoCompare Studio 0.3.1 Phase 3 + Shift A/B Flicker codebase. Do not replace it with a new project. Do not assume that source code already compiles or that a UI control is fully implemented. PROJECT_STATUS.md is the current truth about what is and is not verified.

TASK 0 — BASELINE AUDIT ONLY:
A. Inspect the current Windows environment: MSVC, Windows SDK, CMake, Qt6 MSVC x64, FFmpeg headers/libs/DLLs, GPU and driver.
B. Run scripts/doctor.ps1 and report missing dependencies.
C. Inspect CMakeLists.txt, CMakePresets.json and build scripts.
D. Configure the project and attempt a Release build. Run CTest if configure/build succeeds.
E. Do not start HDR, export, architecture rewrites or unrelated feature work during this task.
F. Fix only blockers necessary to obtain a clean build/test baseline. Keep each fix small and add a regression test where practical.
G. If an external dependency is missing, do not fabricate success or silently change the dependency stack. Report the exact missing package/path and the smallest user action needed.
H. Update PROJECT_STATUS.md, TASKS.md and BUGS.md with actual command lines, exit codes, dependency versions and concise error summaries.
I. Do not create multiple agents or reread the entire repository repeatedly. Use targeted searches and keep context focused.

When finished, report:
1. exact environment versions;
2. configure/build/test commands and exit codes;
3. first remaining blocker, if any;
4. files changed and why;
5. next single task from TASKS.md.

Do not claim the application is release-ready. Stop after the baseline audit and build/test result so I can review it.
```

## Then proceed task-by-task

After Task 0 is reviewed, ask Harness to complete only the next task in `TASKS.md`. Keep the same task/compile/test/update/commit loop. Escalate complex issues with a minimal reproduction and logs rather than asking a model to redesign the entire application.
