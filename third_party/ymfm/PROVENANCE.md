# ymfm (vendored)

- Source: MAME 0.289 tag, `3rdparty/ymfm/src` and `3rdparty/ymfm/LICENSE`
  (https://github.com/mamedev/mame/tree/mame0289/3rdparty/ymfm).
- License: BSD-3-Clause, copyright Aaron Giles (see `LICENSE`).
- One local modification (commit ad8179a6, 16 November 2026): `fm_engine_base::save_restore` in
  `ymfm_fm.ipp` calls `invalidate_caches()` only when restoring, so a read-only run-ahead
  prediction snapshot does not disturb the live engine's cache and channel preparation cadence.
  The vendored original hashed 4fb7fe59…4b9; the modified file hashes 8eaa907c…1608.
  All other files are unmodified. Only the OPM (YM2151) engine is compiled.
- SHA-256: ymfm.h 947eab9c…bbe, ymfm_fm.h 1b27bfb7…5c9, ymfm_fm.ipp 4fb7fe59…4b9 (original; see above),
  ymfm_opm.h cab75025…ee7b, ymfm_opm.cpp 2235d571…22dc, LICENSE 2d2e9213…691c.
- Used so the YM2151 output, timers and busy flag match the MAME reference exactly (PLAN P6).
