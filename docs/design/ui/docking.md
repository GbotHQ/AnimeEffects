# Docking: QML dock host, model and the panel parity table

Status: implemented. The `QDockWidget`/`QMainWindow` dock layer is deleted for
all five dockable panels; `gui::DockLayout` is the docking model and
`gui/DockHost.qml` is its view. This note is the audit the migration started
from, the architecture it chose, and the exact list of what remains Widgets.

## 1. Audit: the panels and the panel surfaces

| panel | scene | host today | QML readiness | what it needs from the window |
|---|---|---|---|---|
| Canvas | none (native) | `MainDisplayWidget` (`QOpenGLWidget`, `GLCorePaintEngine`, `ViewportInput`) + `ProjectTabBar` | not QML and not a dock panel: a fixed centre leaf | GL context, project, driver, view settings |
| Tools | `qml/ToolsPanel.qml` | `ToolWidget` (`QWidget` + `QQuickWidget`) | complete | `ToolViewModel`, `QmlTheme`, key bindings, driver, mask paint requests |
| Properties | `qml/PropertiesPanel.qml` | `PropertyWidget` (`QWidget` + `QQuickWidget`), beside `CommandLogView` in a `ThinSplitter` | complete (the panel's own scene) | `InspectorViewModel`, `QmlTheme`, project slots, mask thumbnail image provider, asset chooser |
| Object Tree | `qml/ObjectTreePanel.qml` | `ObjectTreeWidget` (a panel inside the Animation dock) | complete, but it is not a top-level dock | `ObjectTreeModel`, thumbnails, timeline slot wiring |
| Exports | `qml/ExportsPanel.qml` | `ExportsWidget` (`QWidget` + `QQuickWidget`) | complete | `ExportHistoryModel`, `ExportQueue`, `QmlTheme`, export-again signal |
| Assets | none | `AssetsWidget` (`QWidget` + `ResourceTreeWidget`) | **Widgets-only** for the asset tree, as the Animation panel is for the timeline | project, `ViaPoint` (asset notifications), the file chooser |
| Animation | none | `TargetWidget`: `ObjectTreeWidget` (QML scene) + `TimeLineWidget` (`CanvasPainter` + `QCanvasPainterWidget`) + `TimeLineHeader` + `PlayBackWidget` + optional `GraphPanelWidget` (ImGui/GL) | **Widgets-only** for the timeline, ruler, lanes, transport and graph | project, driver, `MainDisplayWidget` frame axis, key menu |

The old dock layer:

| piece | what it owned | where it went |
|---|---|---|
| `QDockWidget` (`DockPanel`) | areas, float windows, title bars, custom frame/resize ring | deleted; replaced by `DockLayout` leaves and `DockFloatWindow` |
| `DockTabBar` + `DockTabBarFilter` | one tab bar class for a lone panel and a group; drag, context menu, double-click float | deleted; `DockTab.qml` + `DockLayout` drag |
| `DockDropOverlay` | drag target resolver, preview, MIME drag | deleted; `DockLayout::beginDrag/updateDrag/endDrag/resolveDrop` + `qml/DockHost.qml` preview |
| `DockSash` | 12px hitboxes over `resizeDocks` seams, hairline, collapse at half-min | deleted; `DockSash.qml` + `DockLayout::beginSashDrag/dragSashTo` |
| `DockSlots` | area/rect derivation for empty slots and groups | deleted; `DockLayout` computes the split tree and the area of each leaf |
| `MainWindow::placeDock`/`applyPanelMetrics`/`innermostDock` | `addDockWidget`/`splitDockWidget`/`tabifyDockWidget`, area size ranges | deleted; `DockLayout::movePanelToTab`/`splitPanel` and `DockMetrics` minimums |
| QMainWindow `saveState`/`restoreState` | dock layout | never used by this app; new JSON state in `DockLayout::saveState`/`restoreState` |

## 2. Architecture

```
MainWindow (QMainWindow, the window shell is unchanged)
└── DockHost (QWidget, central widget)
    ├── native panel surfaces (children, positioned by DockLayout rectangles)
    │   ├── MainDisplayWidget   (fixed "canvas" leaf, no chrome)
    │   ├── ToolWidget          (QQuickWidget: ToolsPanel.qml)
    │   ├── ThinSplitter        (PropertyWidget + CommandLogView)
    │   ├── ExportsWidget       (QQuickWidget: ExportsPanel.qml)
    │   └── TargetWidget        (Widgets-only Animation panel)
    └── DockHostQuickWidget (QQuickWidget, raised above the surfaces)
        └── DockHost.qml: tab strips, sashes, drag ghost, drop preview
```

- **The model owns the layout.** `DockLayout` is a tree of horizontal/vertical
  splits and leaf tab groups. It computes every rectangle, distributes the
  flexible pane (the one containing the canvas), enforces the `DockMetrics`
  minimums, derives each leaf's `DockArea` from its path relative to the canvas,
  performs tab moves/splits/closes/floats and serializes the tree. It is
  widget-free, so `dock_layout` drives all of it headless.
- **The QML scene is the chrome, not the panels.** The scene draws the 32px tab
  strips (same height as the old `QTabBar`), the 1px sashes and the drag
  ghost/preview. It reads only the model's rectangles.
- **The native surfaces are seated from the model.** `DockHost` sets each
  active panel's geometry to `DockGroupItem::contentRect()`. Inactive tabs are
  hidden; a floating panel's widget is reparented into its tool window.
- **The mask is the embedding boundary.** A `QQuickWidget` can not contain
  native widgets, and the panel contents must stay native (the canvas is a
  `QOpenGLWidget`, the Animation panel is Canvas Painter/ImGui, and the other
  panels are already QQuickWidgets). So the chrome is a sibling raised above the
  surfaces and its `QWidget::mask` is exactly the chrome rectangles. Qt hit-tests
  a masked child only inside its mask, so content-area input reaches the panel
  underneath; while a drag is in flight the mask grows to include the ghost and
  the preview rectangle, which is how QML paints over a native surface without a
  translucent layer or a second overlay window. `dock_host_widget` asserts this
  with `QWidget::childAt` (a content point resolves to the panel, a tab-strip
  point to the chrome).
- **A popup opened from the chrome must be a window popup, not an in-scene one.**
  The same mask clips everything the scene paints outside it, so a Menu left in
  the scene is invisible past the tab strip and cannot take a click: measured
  2026-12-01, right-clicking a tab put "Float panel"/"Close panel" in the
  accessibility tree while the screen showed nothing, and a click at the menu's
  own reported row reached the Properties panel underneath. `DockTab.qml` sets
  `popupType: Popup.Window` (the header menus use the same type for the same
  reason, `HeaderMenu.qml`), and `dock_host_scene` gates it. Any future popup
  opened from this scene needs the same treatment; a tooltip that must sit
  inside the strip is the only exception.
- **Why not one QML scene for everything?** The QML panels could be loaded into
  the chrome scene as items, but the canvas and the Animation panel can not, so
  the scene would still need native holes and a mask; the panel hosts own
  project/driver/image-provider wiring that is not QML state. Keeping each panel
  as its existing host preserved every feature 1:1 and avoided a second
  rendering path.
- **Floating** is a frameless `Qt::Tool` window (`DockFloatWindow`) with a 6px
  resize band and a QML title bar (`DockFloatBar.qml`: title, Dock, Close). It is
  not a `QDockWidget`; floating is model state (`DockPanelItem::floating`), and
  docking back is `DockLayout::dockPanel`, which inserts the panel into its
  remembered group/area. The first float opens over the pane it came from
  (`lastDockedContent()` mapped to the screen); later floats reuse the window's
  remembered screen geometry.

### Interactions mapped 1:1

| interaction | old implementation | QML dock |
|---|---|---|
| tabs / group | Qt dock area + `DockTabBar` | `DockGroup.qml` + `DockLayout` leaf |
| activate tab | click / Qt | `DockLayout::activate`, `DockTab.qml` |
| reorder inside a tab strip | `QTabBar` movable drag | tab drag with insertion index from `setTabGeometry` |
| drop as tab | `tabifyDockWidget` | centre band of a group → `movePanelToTab` |
| drop as split | `splitDockWidget` + area rules | 30% edge bands → `splitPanel` (any side of any group, including the canvas) |
| drop outside → float | drag outside the window | pointer outside the host → `floatPanel` |
| Esc cancels the drag | `QDrag`'s own cancel | `Shortcut` in `DockHost.qml` → `cancelDrag` |
| tab close | panel context menu "Hide panel" | close button on the active/hovered tab, Delete key, context menu, Panels menu |
| reopen | Panels menu / header slot | same commands → `showPanel` (remembered group → area → new split) |
| float / dock | tab double-click, context menu | tab double-click, context menu, `DockFloatBar` Dock |
| sash resize | `DockSash` + `resizeDocks` | `DockSash.qml` + pixel-size model |
| drag-to-collapse | below half the minimum | same threshold, folds the pane to 0 and keeps the seam as the way back |
| slot toggles (header) | `DockSlots` + `setVisible` | `DockLayout::toggleArea` (hidden groups keep their size) |
| Panels menu | one checkable command per dock | same commands, state read from the model |
| layout persistence | none (window size only) | `dock/layout` JSON, versioned, v0 area-list migration |
| keyboard shortcuts | `KeyForwardingQuickWidget` | `DockHostQuickWidget` forwards every key the scene did not accept |
| accessibility | QTabBar tabs, dock titles | every tab is `Accessible.PageTab` with its name/selected state; close is a named button; slot glyphs unchanged |

### Sizing

The layout reuses `DockMetrics` (`kMinWidth` 200, `kMinHeight` 160, collapse at
half the minimum) plus `kTabStripHeight` 32. A split gives each child its
preferred pixel size and gives the remainder to the child containing the canvas
(so the sidebars keep their width when the window grows, as the central-widget
layout did). Sashes write pixel sizes and the layout clamps to minimums; a pane
dragged below half its minimum folds away and its seam stays at the boundary to
drag it back. A panel docked back after floating (or reopened from the Panels
menu) restores its last docked content extent when the pane has to be recreated;
a panel that was never docked opens at the design's 50% split.

## 3. Parity table

| panel | dockable | QML panel scene | native surface | remaining Widgets dependency | parity |
|---|---|---|---|---|---|
| Tools | yes | `ToolsPanel.qml` | `ToolWidget` QWidget+QQuickWidget | host QWidget wrapper only | 1:1 |
| Properties | yes | `PropertiesPanel.qml` | `PropertyWidget` + `CommandLogView` in `ThinSplitter` | host wrapper, panel-internal splitter, `QTextEdit` log | 1:1 |
| Object Tree | inside Animation | `ObjectTreePanel.qml` | `ObjectTreeWidget` (QQuickWidget host) | host wrapper | 1:1 (not a top-level dock) |
| Exports | yes | `ExportsPanel.qml` | `ExportsWidget` QWidget+QQuickWidget | host wrapper only | 1:1 |
| Assets | yes | none | `AssetsWidget` QWidget + `ResourceTreeWidget` | **the whole panel is Widgets**; the improvement is where the browser lives, and the panel is the documented temporary host shape | 1:1 (was the non-modal Project assets dialog) |
| Animation | yes | none | `TargetWidget` + `TimeLineWidget` + `GraphPanelWidget` | **the whole panel is Widgets/Canvas Painter/ImGui** | 1:1 (documented temporary host) |
| Canvas | fixed centre | none | `MainDisplayWidget` QOpenGLWidget | **native GL viewport** | 1:1 |

Exact remaining Widgets dependencies in the dock path:

1. `MainDisplayWidget` (`QOpenGLWidget`) — the canvas. Not a panel; the dock
   treats it as the fixed centre leaf.
2. `TargetWidget` and its children `TimeLineWidget`, `TimeLineEditorWidget`,
   `FrameRuler`/`FrameRulerCanvas`, `TimeBodyCanvas`, `TimeLineHeader`,
   `PlayBackWidget`, `GraphPanelWidget` — the Animation panel. The timeline and
   graph are Canvas Painter/ImGui surfaces with their own GL epochs; they are
   hosted unchanged as a dock content widget (explicitly documented, not
   silently dropped).
3. `ObjectTreeWidget` — a QWidget host whose scene is `ObjectTreePanel.qml`.
4. `PropertyWidget` + `CommandLogView` + `ThinSplitter` — the Properties content
   and its internal pane split (not docking).
5. `ToolWidget` and `ExportsWidget` — QQuickWidget hosts; `AssetsWidget` — the
   `ResourceTreeWidget` asset browser, a Widgets panel like the Animation one.
6. `QMainWindow` — the window shell (menu widget, central widget, size
   persistence). No dock APIs are used.
7. `DockHostQuickWidget` — the QQuickWidget chrome layer; `DockFloatWindow` —
   the floating tool window frame.

Everything else that was docking (`DockPanel`, `DockTabBar`, `DockDropOverlay`,
`DockSash`, `DockSlots`, `QDockWidget` itself) is gone.

## 4. Tests and screenshots

- `tests/dock_layout.cpp` — the model: default tree and areas, tab
  activation/close/reopen, splits, tab moves, sash drags and the half-minimum
  fold, drag targets (tab/split/canvas/outside), persistence round-trip and the
  version-0 bridge, slot toggles, the tiny-window clamps.
- `tests/dock_host_scene.cpp` — the real `DockHost.qml` in an offscreen
  `QQuickWindow`: tabs are `QAccessible` page tabs by name, close is a named
  button, the drag preview/ghost appear and clear, and the four states are
  written to `build/shots/dock-*.png`.
- `tests/dock_host_widget.cpp` — the native half: four native probes plus the
  canvas, no `QDockWidget` anywhere, surfaces match the model's content
  rectangles, the mask lets content input through while the strip/seam take the
  chrome, persistence into a second host, float/dock reparenting, slot toggles.
- Screenshots (all under `build/shots/`, offscreen or a private Xvfb; never the
  user's display):
  - `dock-before-widgets.png` — the old `QDockWidget`/`DockPanel` layer, captured
    from the pre-migration sources with placeholder surfaces. This is the
    structural "before": areas, tab rails and the title rows.
  - `dock-default.png`, `dock-active.png`, `dock-drag.png`, `dock-split.png` —
    the real `DockHost.qml` over the real model, rendered by an offscreen
    `QQuickWindow` (default, an activated tab, a live drag preview/ghost, a
    split). They paint only the chrome; the host's native surfaces are covered
    in the application.
  - `dock-host-native.png` — `DockHost` with four coloured native probe surfaces
    plus the canvas, so the composition (tab strip above, panel below, seams
    between) is visible in one image.
  - `dock-app-after.png` — the REAL application (Debug, sample PSD + fixture
    project) on a private 1440x900 Xvfb: Tools, canvas, Properties/Exports and
    the Animation timeline + object tree around the QML tab rails.
- **Xvfb capture note (MEASURED):** with Qt's default RHI backend on a bare Xvfb
  (no compositor, no window manager) the panel `QQuickWidget` scenes stay
  unpainted while the dock chrome still draws; with `QT_QUICK_BACKEND=software`
  the same run renders every panel. The screenshot was taken with the software
  backend. The dock host's own native-composition test shows the same
  arrangement offscreen, so this is the environment's GL path, not the dock's
  layout.
- Run: `QT_QPA_PLATFORM=offscreen build/tests/Debug/dock_layout`,
  `... dock_host_scene build/shots`, `... dock_host_widget build/shots`.
  The application itself: `QT_QPA_PLATFORM=offscreen` is enough for the model
  and scene tests; the app screenshot used a private `xvfb-run` session with
  `QT_QUICK_BACKEND=software`.
