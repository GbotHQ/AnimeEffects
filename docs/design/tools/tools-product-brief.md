# Tool product-quality audit: brief

Status: audit brief. No implementation decision has been made from this workstream
yet.

## User instruction

> One last thing to add, some tools suck product wise, e.g. the FFD pull tool (not
> the brush).

The point is product design and usability, not only shader/math correctness. A tool
can be technically functional and still be bad to use: unclear purpose, bad hit
targets, no feedback, awkward gesture, misleading panel, poor discoverability,
inconsistent with sibling tools, destructive side effects, or a surface shaped by
implementation history rather than a user's task.

## User observations

> One last thing to add, some tools suck product wise, e.g. the FFD pull tool (not
> the brush).

> Well the core issue, which Im sure the audit will find is that there is only so
> much use of moving a single vertex. No other software would have a "move a
> single vertex" tool.

> Also obviously with what I said, removal wouldnt be the right choice, if a tool
> underserves a need, you dont remove it, you make it serve that need better.

These observations are starting points for an independent audit, not conclusions
it must reach. Test them critically: establish what the single-vertex interaction
actually enables and who needs it, decide whether any problem is utility/scope,
interaction, discoverability, consistency or something else, and identify the
underlying need the tool should serve. The user rejects removing an underserving
tool: evaluate how to rework, expand, reposition, or integrate it into a broader
interaction so it serves that need better, while still being candid about what
need is real and what tradeoffs follow. Likewise, do not assume any other tool is
bad before examining its real user story and alternatives. Report evidence for
and against the user's concern rather than arguing toward a predetermined
verdict.

## Scope

Audit the editing tools as products, starting with the example called out by the
user:

- **The FFD single-vertex "pull" tool, not the FFD brush.** Verify what the current
  UI/internal names are (`FFDParam::Type_Drag` / `ffd::DragMode`, currently labelled
  "Move vertex"; the brush is `Type_Pencil` / `BrushMode`, "Deform mesh", plus
  `Type_Smooth` and `Type_Eraser`). Treat the user's "pull" description as the
  single-vertex drag/pull interaction and inspect what it actually does and feels
  like in the real UI, including hover, press, drag, release, selection, focus
  radius, cursor/feedback, multi-target behavior, keying/undo, and what controls
  the panel exposes (or hides).
- **Other tools and their product surface.** Survey the seven tools in the dock
  (Pan, Transform, Bone editor, Pose editor, Mesh editor, Free-form deformation,
  Mask paint), their modes/subtools (including Pose "Pull bones", Mesh, Bone,
  Mask, and the recently added FFD smooth), tool panels/ToolsPanel QML, tooltips,
  mode names/icons/order, cursor and visual feedback, modifier/secondary-button
  conventions, defaults/persistence, selection rules, keying/auto-key, undo, and
  error/empty selection behavior.
- **Keep it grounded.** Cite actual files, labels, interactions and tests. Do not
  invent problems from code style alone; explain the user-visible failure and who
  it hurts. Distinguish real defects from taste. Identify which tools are
  fundamentally fine and only need polish, versus tools whose interaction model
  should be reconsidered.

## Questions to answer

1. What exactly is the FFD single-vertex pull/drag tool doing today, step by step,
   and why does it fall short product-wise? What is its underlying user story
   compared with the FFD brush? What need should this tool serve, and how should
   it be reworked/expanded (or integrated into a broader interaction) to serve
   that need well?
2. What are the top product defects across the tool set (e.g. discoverability,
   naming, hit areas, feedback, mode confusion, gesture consistency, keying/undo,
   panel truthfulness, target selection, pan/zoom/modifier collisions)?
3. What concrete changes would make the biggest product difference, ordered by
   leverage and risk? For each: user-visible behavior before/after, affected
   files/APIs, and how we would prove it with tests or interaction gates.
4. What should not be touched because it is already good or would be churn?

## Constraints

- This worktree is `~/dev/.agent-work/wt/tools-product-audit`,
  branch `feat/tools-product-audit`, based on `221db3b7`.
- Audits are read-only for source/build/test artifacts: write only the assigned
  audit document(s), no source edits, no builds/tests, no commits/pushes.
- Never touch, stage or commit the user's `notes.md`.
- Be critical and concrete; do not rubber-stamp existing agent-authored comments,
  docs or tests. Existing implementation comments often explain why something
  exists, not whether its product design is good.
- C++ string rules and `/home/gambot/dev/.agent-work/TEST-RULES.md` apply to any
  follow-up implementation (no fixed sleeps, tests must be able to fail, Qt Test /
  normal CTest registration).

## Deliverables

- `docs/design/tools/ffd-tools-product-audit.md`: deep-dive on FFD modes/product
  UX, especially the single-vertex drag/pull tool versus the brush, with concrete
  rework/expansion options (and a critical account of what need the tool should
  serve), interaction specs and acceptance-test gates.
- `docs/design/tools/all-tools-product-audit.md`: critical product survey across
  all tools/panels, top issues ranked, quick wins vs deeper interaction-model
  changes, testability notes and explicit non-problems.
