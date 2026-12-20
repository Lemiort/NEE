# Screen Space Reflections: Coherence Plan

Goal: stop reflections from breaking into stretched, spaghetti-like fragments
on glossy surfaces. The traces are not a neon special case: any mirrored
structured content can be shattered into isolated dots and smears, because
the march's hit positions disagree between neighbouring pixels and nothing
filters or stabilises the result. Neon is simply bright enough and common
enough to see. This plan scopes the engine-side fix as two sequential PRs;
Mechapunk-side tuning (stride 2.0, 64 honest steps) already landed there.

## Evidence (surveyed 2026-12-20)

- Mechapunk screenshots, night: isolated magenta/white halos with bright
  cores on a paneled facade's glass bands, and a vertically elongated smear
  on a black tower's facade band. The facades carry no such neon themselves;
  the colours come from elsewhere in the scene, mirrored onto the glass.
- Bloom set to 0 leaves the traces unchanged: bloom only ever added a skirt;
  the substance is what the SSR pass writes into the light target.
- The game predating SSR was clean: causation is settled, no A/B needed.
- The earlier diagonal hatch on the towers was a different family (coarse
  stride aliasing against the ~1.5 m pane grid) and is gone after the
  Mechapunk-side stride fix (`stepScale` 4.0 → 2.0, commit 8bf32d3).

## Root causes in the march (`shaders/DSScreenSpaceReflections.fsh`)

1. **Single unfiltered tap at the hit.** The hit colour is one bilinear
   sample of the light target at `hitUv`. Any disagreement between
   neighbouring pixels' hit positions (grazing geometry, depth-compare
   flips, normal precision) lands in the image verbatim; small bright
   features mirror as lone dots and smears instead of coherent patches.
2. **Depth slack: the comment and the formula disagree.** Line 88 computes
   `slack = thickness·depthBiasScale/d²` in window depth. The comment above
   it claims the slack "widens for the point's distance"; it does not.
   Window depth for a perspective projection satisfies
   `dw/dd = f·n/((f−n)·d²)`, so a window slack of `T/d²` implies a world
   tolerance of `T·(f−n)/(f·n)` ≈ `T/near` — *constant* with distance and
   nearly independent of far (~10 cm at the defaults). What degrades with
   distance is the slack-to-noise ratio: world-position reconstruction
   error grows like `d`, so the window-depth noise grows like
   `fn/((f−n)·d)` while the slack shrinks like `1/d²`; past a few hundred
   metres (aerial Mechapunk views) the compare is noise-dominated and
   neighbouring pixels flip hit/miss on noise.
3. **No filtering, no stabilisation.** No blur kernel at the hit, no
   jitter, no temporal accumulation (decision 6 of the main plan): every
   per-pixel disagreement survives to the final image.

## PR 1 — March coherence (surgical)

Smallest changes that attack the stretch on all surfaces. No new buffers,
no frame-dependent state; the pass stays deterministic.

### 1.1 Honest depth slack

- Add `nearPlane`/`farPlane` uniforms (the camera already exposes
  `GetZNear`/`GetZFar`; upload them with the other camera uniforms).
- Replace the heuristic with the derived window slack
  `worldTolerance·f·n/((f−n)·d²)`, where `worldTolerance =
  thickness·depthBiasScale·(1 + distance·slackWidenScale)`. The widen term
  restores the comment's intent — slack that grows where the noise does —
  and `slackWidenScale` defaults small (start at 0.0, i.e. constant world
  tolerance, then tune).
- Note the tightening: the derived base tolerance is `thickness·
  depthBiasScale` (~1 cm), about ten times tighter than the old heuristic's
  accidental ~10 cm; `slackWidenScale` (then `depthBiasScale`) is the knob
  if the A/B shows more hit/miss flips than before.
- Fix the comment to state what the formula does.
- Cost: ALU only. Risk: a too-wide slack leaks hits through thin distant
  geometry; the widen term is opt-in per value, not forced.

### 1.2 Depth-aware stepping

- Cap each march step by the window-depth gap to the surface at the sample:
  when the gap is below a threshold (derived in world units via the same
  `f·n/((f−n)·d²)` factor), scale the step down by the gap ratio with a
  floor. Neighbouring pixels then resolve the crossing at consistent depth
  differences instead of disagreeing about where a coarse step crossed.
- Honest note: the existing binary refinement already localises the hit in
  depth, so the expected win here is modest — the value is in hit *decisions*
  agreeing between pixels, not hit precision. Keep it small; if the visual
  A/B shows no improvement, drop it from the PR rather than carry it.

### 1.3 Roughness-proportional hit blur

- Replace the single tap at `hitUv` with a small fixed kernel (4–8 taps,
  normalised weights, taps outside the screen dropped and renormalised).
- Radius in pixels: `roughness·hitBlurScale·(1 + hitDistance/maxDistance·
  hitBlurDistanceStretch)`, clamped to `[0, hitBlurMaxRadius]`. The
  roughness factor keeps true mirrors sharp (roughness → 0 gives a single
  tap); the distance stretch gives the worst grazing hits the most filtering.
- This is a *coherence filter*, not the prefiltered-environment blur that
  decision 5 of the main plan rejected: it blurs the already-lit hit colour
  by a couple of pixels to hide march disagreement; it does not integrate
  the BRDF lobe and needs no prefiltered radiance. Record the amendment.
- Cost: a handful of extra light-target fetches per reflecting pixel.
- Optional companion, flagged for decision: a hit-luminance clamp (firefly
  clamp) tames harsh cores outright but dims legitimate neon mirrors, so it
  dulls the showcase. Leave out unless the blur leaves cores visible.

### 1.4 Proof

- The engine demo's glossy showcase gets a structured emitter (a striped
  emissive panel) so `--shot` shows coherent rather than dotted reflections.
- Full build + ctest green; Mechapunk re-shoots the same views after the
  submodule bump (downstream, outside this plan).

## PR 2 — Temporal stabilisation (subtask 4 territory)

Averages whatever per-pixel disagreement survives PR 1 into stability.
Frame-dependent state; the pass stops being single-frame deterministic.

### 2.1 History buffers

- The pass owns a history radiance target (RGBA16F, G-buffer-sized) and a
  history depth target storing the reflecting surface's **view-space depth**
  (projection-independent, so it survives camera motion). Written after the
  march; read only through reprojection, never as a draw buffer, so the
  scratch/fold discipline of decision 3 is untouched.
- Invalidated on resize, on first enable, and by an explicit
  `InvalidateHistory()` for camera cuts (teleport detection via matrix
  deltas is fragile; an explicit call is honest).

### 2.2 Jitter and reprojection

- Jitter the reflection direction by a sub-pixel angle from a per-pixel
  hash of (screen coordinates, frame index): each frame samples a slightly
  different ray, so the accumulation averages the march's stepping noise.
  The alternative (jittering the march start along the surface tangent) is
  recorded but not preferred: direction jitter decorrelates distant hits
  more where the stretch is worst.
- Reproject the reflecting surface's world position with the stored
  previous view-projection to the history uv; sample history radiance and
  history depth there.

### 2.3 Reject and accumulate

- Reject when `|length(prevCameraPos − position) − storedViewDepth|`
  exceeds a threshold scaled by distance: the surface that was visible at
  the history uv lies elsewhere now (disocclusion or motion), so the
  history is stale and the pixel takes its own colour.
- Otherwise blend: `mix(history, current, 1 − historyWeight)`, with
  `historyWeight` a setting (start around 0.75, tune against Mechapunk's
  motion). Rejected pixels use weight 0.
- The previous camera position and view-projection are captured per frame
  alongside the frame counter.

### 2.4 Proof and determinism

- The pass becomes frame-dependent: GL tests render N frames and compare
  the converged result; a static-camera test asserts convergence to the
  non-temporal output within tolerance, and a moving-camera test asserts a
  known reflection updates within K frames after the motion stops (no
  permanent ghost).
- `temporalEnabled` defaults to false so existing single-frame tests and
  consumers keep their behaviour; Mechapunk opts in.
- Decision 6 of the main plan ("no jitter and no temporal accumulation in
  v1") is amended by this PR: v1's determinism was a testing choice, and
  the shimmer it recorded as a v1 limit is what this PR fixes.

## Subtasks (sequential; each must build clean and pass ctest)

PR 1:
- [x] **1. Honest depth slack** — near/far uniforms, derived window slack
      with the widen term, corrected comment; CPU tests pin the pure maths
      (new twins in `src/ScreenSpaceReflections.cpp`: slack from world
      tolerance and distance, its constancy under fixed f/n, monotonicity
      in the widen term) in the pattern of
      `tests/ScreenSpaceReflectionsTests.cpp`.
- [x] **2. Depth-aware stepping** — gap-derived step cap with a floor; CPU
      tests pin the step scaling; drop the item if the A/B shows nothing.
- [x] **3. Hit blur kernel** — fixed normalised kernel, radius maths,
      on-screen renormalisation; CPU tests pin the radius curve and weight
      sum; a GL test in the pattern of
      `DeferredPipelineFoldsScreenSpaceReflectionsOnlyWhenWired` renders a
      small emissive dot mirrored in a gloss floor and asserts the
      reflection spreads over several pixels with its energy conserved
      within tolerance.
- [x] **4. Demo proof** — striped emissive panel in the showcase, `--shot`
      evidence; full build + ctest green.

PR 2:
- [x] **5. History buffers and invalidation** — radiance and view-depth
      targets, resize/enable/explicit invalidation; CPU tests for the
      lifecycle predicates.
- [x] **6. Jitter, reprojection, reject, accumulate** — hash jitter bounds
      CPU-tested (within ±0.5 px), reprojection reject predicate
      CPU-tested (accept on match, reject on displacement, scale the
      threshold), blend curve CPU-tested; GL convergence tests per 2.4.
- [x] **7. Settings and docs** — `temporalEnabled`, `historyWeight`,
      `jitterScale`, reject threshold in `ScreenSpaceReflectionSettings`
      with defaults pinned by the settings test; decision 6 amendment
      written into the main plan.

## What this does not fix (recorded, accepted)

- Off-screen and transparent content: the sky fallback and decision 10
  limits stand.
- Truly grazing reflections of geometry just off-frame: no screen-space
  technique can resolve them; the distance and edge fades cover the worst.
- Moving reflectors: temporal accumulation fades ghosts over
  `historyWeight`'s time constant but does not eliminate them; reflection
  probes (main plan, later option) are the real answer.
- Half-resolution march with upsample (also subtask 4): a frame-time item,
  not a coherence item; not scheduled here.

## Build / test commands (from AGENTS.md)

```bash
cmake --build build/build/Release
ctest --test-dir build/build/Release --output-on-failure
```