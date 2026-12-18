# Code taken from other projects

This file lists every piece of code tam-taos takes from another project.
An idea taken without its code goes in `ideas/`, not here.

## Make timing helper

- **Project:** tam-idol, the Tamlinux repository standard,
  https://github.com/greenermoose/tam-idol
- **License:** GPL-3.0-or-later (same author as tam-taos)
- **Source:** `tools/make-timer.lua`, at tam-idol 1.8.1
  (commit 86a0030)
- **Here:** `tools/make-timer.lua`
- **Changes:** none; copied verbatim, as every tam-idol repository
  carries its own copy for offline builds.
- **Taken:** 2026-12-18

## How to record a piece

One section per piece, newest last:

    ## <what it is>

    - **Project:** name and URL
    - **License:** the project's license
    - **Source:** file path in the project, and the commit it came from
    - **Here:** the file or files it now lives in
    - **Changes:** how it was rewritten or reshaped, and why
    - **Taken:** YYYY-MM-DD

Add the project's copyright notice to `COPYRIGHT` in the same commit.
When upstream fixes a bug in code we took, check whether our copy has
the same bug, and record what we did in `bugs/`.
