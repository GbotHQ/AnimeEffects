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

## Method correction

"Not the brush" was only the user's way of identifying which FFD control they
meant, not a request to benchmark the tool against the brush or choose between
them. Product design starts from the animator's task and intended outcome, not
from sibling implementation categories. The audit must not frame one tool as a
competitor of another or derive requirements from a comparison to the brush.

Use this order instead:

1. Define the animator's workflow and the job the tool is meant to do: what are
   they making, at what point in the workflow, and what outcome/control do they
   need?
2. Observe the current interaction in that workflow: mental model, affordances,
   feedback, precision, effort, errors and where it breaks down.
3. State the product problem without presupposing a particular control scheme,
   mode structure or fix.
4. Generate interaction concepts from the task, including what the tool should
   let the user select/manipulate, how they discover it, and how it behaves over
   time; compare concepts on user outcomes and tradeoffs.
5. Recommend a design with interaction flow, states, controls/copy, edge cases
   and testable acceptance criteria; map to code only after the design is sound.

## Scope

Audit the editing tools as products, starting with the example called out by the
user:

- **The FFD single-vertex "pull" tool.** "Not the brush" only disambiguates the
  mode; verify the current UI/internal names (`FFDParam::Type_Drag` /
  `ffd::DragMode`, currently labelled "Move vertex"; the pencil/brush is
  `Type_Pencil` / `BrushMode`, "Deform mesh", plus `Type_Smooth` and
  `Type_Eraser`) so the right interaction is studied. Inspect what it actually
  does and feels like in the real UI, including hover, press, drag, release,
  selection, focus radius, cursor/feedback, multi-target behavior, keying/undo,
  and what controls the panel exposes (or hides), then design the tool around
  the animator's job rather than around the brush.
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

1. What animator workflow/job is the FFD single-vertex pull/drag tool meant to
   serve, what is it doing today step by step, and why does it fall short
   product-wise? What interaction model would serve that job well in this
   application (including selection/control of geometry, feedback, time/keying
   and discoverability), independent of how the brush works?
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
  UX, especially the single-vertex drag/pull tool as a product design problem:
  animator workflow, underlying job, why the current interaction falls short,
  alternative concepts, and a concrete recommended design with interaction specs
  and acceptance-test gates (no brush comparison).
- `docs/design/tools/all-tools-product-audit.md`: critical product survey across
  all tools/panels, top issues ranked, quick wins vs deeper interaction-model
  changes, testability notes and explicit non-problems.
