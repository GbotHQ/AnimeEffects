#ifndef CTRL_FFDPARAM
#define CTRL_FFDPARAM

#include <QString>
#include "ctrl/Brush.h"

namespace ctrl {

// The FFD tool's parameters. The BRUSH is the shared one (ctrl/Brush.h): size,
// hardness, flow, pressure switches and the erase flag, so this tool reads and
// behaves like the mask brush and the influence brush instead of carrying its own
// three-step hardness and a duplicate erase parameter set.
//
// `type` stays what it always was - a MODE, not a brush property. The persisted
// values do not reorder: Type_Drag is Edit points (the default), Pencil is the
// Deform brush, Smooth relaxes the displacement field and Eraser pulls it back.
// Smooth was appended so a saved enum keeps its value.
class FFDParam {
public:
    enum Type { Type_Drag, Type_Pencil, Type_Eraser, Type_Smooth, Type_TERM };
    enum SelectionShape { Selection_Box, Selection_Lasso };

    FFDParam()
        : type(Type_Drag),
          brush(),
          blur(0.0f),
          focusRadius(1.0f),
          falloff(true),
          falloffRadius(96.0f),
          falloffHardness(0.5f),
          selectionShape(Selection_Box) {
        brush.radius = 100.0f;
        brush.hardness = 0.5f;
        brush.flow = 0.5f;
        brush.spacing = 0.125f;
        // the mesh brush has no per-stroke cap (a displacement cannot be re-blended
        // like alpha), so its panel shows Flow and not Opacity
        brush.opacity = 1.0f;
    }

    Type type;
    BrushParam brush;
    float blur;         // the pencil's smoothing pass, 0..1 (not Smooth's strength)
    float focusRadius;  // compatibility: the old drag pick radius (unused by Edit points)

    // Edit points' selection model. These are tool/session state, never persisted
    // in the document: falloff is in DOCUMENT/WORLD pixels so its footprint scales
    // with zoom and works across differently scaled target layers.
    bool falloff;
    float falloffRadius;
    float falloffHardness; // 0..1
    SelectionShape selectionShape;

    // keeps `brush.erase` and the mode in step, whichever one is written
    void setType(Type aType) {
        type = aType;
        brush.erase = (aType == Type_Eraser);
    }
};

// The host-pushed state the Tools dock reads for the FFD panel. It is a snapshot,
// not a document serialization: selection, key status, target scope and the
// active layer's mesh spacing are derived from the editor each time it changes.
struct FFDViewState {
    bool hasTreeSelection = false;
    bool ready = false;
    int targetCount = 0;
    int skippedCount = 0;
    QString targetName;
    QString activeTargetName;
    int frame = 0;
    bool editingKey = false; // every target already has an FFD key at this frame
    int selectedPoints = 0;
    bool canResetSelected = false;
    bool canResetDeformation = false;
    bool activeIsImageGrid = false;
    int imageSpacing = 0;
    bool activeIsCustomMesh = false;
    int customMeshPoints = 0;
};

} // namespace ctrl

#endif // CTRL_FFDPARAM
