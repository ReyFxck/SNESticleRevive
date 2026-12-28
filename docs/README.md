# Development documentation

- [Native PCSX2 game lab](PS2-PCSX2-LAB.md): normal PS2 ELFs, private ROMs and save states, comparable guest-frame windows.
- [Historical technical notes](notes/README.md)
- [Release notes](releases/)

The old standalone `tools/` tree, synthetic chip regressions, artificial ROM fixtures, and portable ROM Lab have been removed from the main branch by the maintainer. Historical documents record old experiments and may still mention commands from the former tree. These are not current runnable instructions. The native game lab is in `.github/lab/`; essential build, caching and publishing code is in `.github/ci/`, and asset/rebuild maintenance scripts are in `.github/maintenance/`. CI checks build deliverables, not gameplay accuracy. Validate performance in the same scene with normal PS2 Release/Diag1 builds, and confirm on physical hardware when possible.
