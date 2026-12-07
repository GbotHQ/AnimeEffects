#include "img/BlendMode.h"
#include "img/BlendModeName.h"

namespace img {

BlendMode getBlendModeFromPSD(const std::string& aMode, bool aCspTslyFlag) {
    // Note: CSP exports its own "Add (Glow)"/"Glow Dodge" modes as plain
    // "lddg"/"div " keys PLUS a "tsly" layer-info flag (value 0 = CSP-specific
    // layer, 1 = plain; verified against a pair of CSP-authored PSDs - the same
    // document exported with the glow modes vs the plain equivalents differs ONLY
    // in that flag, the blend 4CCs are identical). Adobe never writes "tsly", so
    // aCspTslyFlag is false for every non-CSP file. The .anm format carries the
    // modes via the "adgl"/"gldd" quad ids instead.
    if (aMode == "norm") {
        return BlendMode_Normal;
    } else if (aMode == "pass") {
        // pass-through only appears on group records (and is Photoshop's default group
        // mode): the children blend with the backdrop directly, which is exactly what a
        // Normal (non-composite) folder does here
        return BlendMode_Normal;
    } else if (aMode == "dark") {
        return BlendMode_Darken;
    } else if (aMode == "mul ") {
        return BlendMode_Multiply;
    } else if (aMode == "idiv") {
        return BlendMode_ColorBurn;
    } else if (aMode == "lbrn") {
        return BlendMode_LinearBurn;
    } else if (aMode == "lite") {
        return BlendMode_Lighten;
    } else if (aMode == "scrn") {
        return BlendMode_Screen;
    } else if (aMode == "div ") {
        return aCspTslyFlag ? BlendMode_GlowDodge : BlendMode_ColorDodge;
    } else if (aMode == "lddg") {
        return aCspTslyFlag ? BlendMode_AddGlow : BlendMode_LinearDodge;
    } else if (aMode == "over") {
        return BlendMode_Overlay;
    } else if (aMode == "sLit") {
        return BlendMode_SoftLight;
    } else if (aMode == "hLit") {
        return BlendMode_HardLight;
    } else if (aMode == "vLit") {
        return BlendMode_VividLight;
    } else if (aMode == "lLit") {
        return BlendMode_LinearLight;
    } else if (aMode == "pLit") {
        return BlendMode_PinLight;
    } else if (aMode == "hMix") {
        return BlendMode_HardMix;
    } else if (aMode == "diff") {
        return BlendMode_Difference;
    } else if (aMode == "smud") {
        return BlendMode_Exclusion;
    } else if (aMode == "fsub") {
        return BlendMode_Subtract;
    } else if (aMode == "fdiv") {
        return BlendMode_Divide;
    } else if (aMode == "hue ") {
        return BlendMode_Hue;
    } else if (aMode == "sat ") {
        return BlendMode_Saturation;
    } else if (aMode == "colr") {
        return BlendMode_Color;
    } else if (aMode == "lum ") {
        return BlendMode_Luminosity;
    } else if (aMode == "dkCl") {
        return BlendMode_DarkerColor;
    } else if (aMode == "lgCl") {
        return BlendMode_LighterColor;
    }

    return BlendMode_TERM;
}

QString getBlendFuncNameFromBlendMode(BlendMode aMode) {
    switch (aMode) {
    case BlendMode_Normal:
        return QStringLiteral("Normal");
    case BlendMode_Darken:
        return QStringLiteral("Darken");
    case BlendMode_Multiply:
        return QStringLiteral("Multiply");
    case BlendMode_ColorBurn:
        return QStringLiteral("ColorBurn");
    case BlendMode_LinearBurn:
        return QStringLiteral("LinearBurn");
    case BlendMode_Lighten:
        return QStringLiteral("Lighten");
    case BlendMode_Screen:
        return QStringLiteral("Screen");
    case BlendMode_ColorDodge:
        return QStringLiteral("ColorDodge");
    case BlendMode_LinearDodge:
        return QStringLiteral("LinearDodge");
    case BlendMode_Overlay:
        return QStringLiteral("Overlay");
    case BlendMode_SoftLight:
        return QStringLiteral("SoftLight");
    case BlendMode_HardLight:
        return QStringLiteral("HardLight");
    case BlendMode_VividLight:
        return QStringLiteral("VividLight");
    case BlendMode_LinearLight:
        return QStringLiteral("LinearLight");
    case BlendMode_PinLight:
        return QStringLiteral("PinLight");
    case BlendMode_HardMix:
        return QStringLiteral("HardMix");
    case BlendMode_Difference:
        return QStringLiteral("Difference");
    case BlendMode_Exclusion:
        return QStringLiteral("Exclusion");
    case BlendMode_Subtract:
        return QStringLiteral("Subtract");
    case BlendMode_Divide:
        return QStringLiteral("Divide");
    case BlendMode_AddGlow:
        return QStringLiteral("AddGlow");
    case BlendMode_GlowDodge:
        return QStringLiteral("GlowDodge");
    case BlendMode_Hue:
        return QStringLiteral("Hue");
    case BlendMode_Saturation:
        return QStringLiteral("Saturation");
    case BlendMode_Color:
        return QStringLiteral("Color");
    case BlendMode_Luminosity:
        return QStringLiteral("Luminosity");
    case BlendMode_DarkerColor:
        return QStringLiteral("DarkerColor");
    case BlendMode_LighterColor:
        return QStringLiteral("LighterColor");
    default:
        return QStringLiteral("Normal");
    }
}

QString getBlendNameFromBlendMode(BlendMode aMode) {
    switch (aMode) {
    case BlendMode_Normal:
        return BlendModeName::tr("Normal");
    case BlendMode_Darken:
        return BlendModeName::tr("Darken");
    case BlendMode_Multiply:
        return BlendModeName::tr("Multiply");
    case BlendMode_ColorBurn:
        return BlendModeName::tr("Color Burn");
    case BlendMode_LinearBurn:
        return BlendModeName::tr("Linear Burn");
    case BlendMode_Lighten:
        return BlendModeName::tr("Lighten");
    case BlendMode_Screen:
        return BlendModeName::tr("Screen");
    case BlendMode_ColorDodge:
        return BlendModeName::tr("Color Dodge");
    case BlendMode_LinearDodge:
        return BlendModeName::tr("Linear Dodge");
    case BlendMode_Overlay:
        return BlendModeName::tr("Overlay");
    case BlendMode_SoftLight:
        return BlendModeName::tr("Soft Light");
    case BlendMode_HardLight:
        return BlendModeName::tr("Hard Light");
    case BlendMode_VividLight:
        return BlendModeName::tr("Vivid Light");
    case BlendMode_LinearLight:
        return BlendModeName::tr("Linear Light");
    case BlendMode_PinLight:
        return BlendModeName::tr("Pin Light");
    case BlendMode_HardMix:
        return BlendModeName::tr("Hard Mix");
    case BlendMode_Difference:
        return BlendModeName::tr("Difference");
    case BlendMode_Exclusion:
        return BlendModeName::tr("Exclusion");
    case BlendMode_Subtract:
        return BlendModeName::tr("Subtract");
    case BlendMode_Divide:
        return BlendModeName::tr("Divide");
    case BlendMode_AddGlow:
        return BlendModeName::tr("Add (Glow)");
    case BlendMode_GlowDodge:
        return BlendModeName::tr("Glow Dodge");
    case BlendMode_Hue:
        return BlendModeName::tr("Hue");
    case BlendMode_Saturation:
        return BlendModeName::tr("Saturation");
    case BlendMode_Color:
        return BlendModeName::tr("Color");
    case BlendMode_Luminosity:
        return BlendModeName::tr("Luminosity");
    case BlendMode_DarkerColor:
        return BlendModeName::tr("Darker Color");
    case BlendMode_LighterColor:
        return BlendModeName::tr("Lighter Color");
    default:
        return BlendModeName::tr("Normal");
    }
}

QString getQuadIdFromBlendMode(BlendMode aMode) {
    switch (aMode) {
    case BlendMode_Normal:
        return QStringLiteral("norm");
    case BlendMode_Darken:
        return QStringLiteral("dark");
    case BlendMode_Multiply:
        return QStringLiteral("mul ");
    case BlendMode_ColorBurn:
        return QStringLiteral("idiv");
    case BlendMode_LinearBurn:
        return QStringLiteral("lbrn");
    case BlendMode_Lighten:
        return QStringLiteral("lite");
    case BlendMode_Screen:
        return QStringLiteral("scrn");
    case BlendMode_ColorDodge:
        return QStringLiteral("div ");
    case BlendMode_LinearDodge:
        return QStringLiteral("lddg");
    case BlendMode_Overlay:
        return QStringLiteral("over");
    case BlendMode_SoftLight:
        return QStringLiteral("sLit");
    case BlendMode_HardLight:
        return QStringLiteral("hLit");
    case BlendMode_VividLight:
        return QStringLiteral("vLit");
    case BlendMode_LinearLight:
        return QStringLiteral("lLit");
    case BlendMode_PinLight:
        return QStringLiteral("pLit");
    case BlendMode_HardMix:
        return QStringLiteral("hMix");
    case BlendMode_Difference:
        return QStringLiteral("diff");
    case BlendMode_Exclusion:
        return QStringLiteral("smud");
    case BlendMode_Subtract:
        return QStringLiteral("fsub");
    case BlendMode_Divide:
        return QStringLiteral("fdiv");
    // CSP's own quad ids for the glow modes (the .anm format). CSP writes
    // these modes to PSD as plain "lddg"/"div " (no way to distinguish them
    // from the standard modes there), so there is no PSD import mapping.
    case BlendMode_AddGlow:
        return QStringLiteral("adgl");
    case BlendMode_GlowDodge:
        return QStringLiteral("gldd");
    case BlendMode_Hue:
        return QStringLiteral("hue ");
    case BlendMode_Saturation:
        return QStringLiteral("sat ");
    case BlendMode_Color:
        return QStringLiteral("colr");
    case BlendMode_Luminosity:
        return QStringLiteral("lum ");
    case BlendMode_DarkerColor:
        return QStringLiteral("dkCl");
    case BlendMode_LighterColor:
        return QStringLiteral("lgCl");
    default:
        return QStringLiteral("    ");
    }
}

BlendMode getBlendModeFromQuadId(const QString& aName) {
    if (aName == QLatin1String("norm")) {
        return BlendMode_Normal;
    } else if (aName == QLatin1String("dark")) {
        return BlendMode_Darken;
    } else if (aName == QLatin1String("mul ")) {
        return BlendMode_Multiply;
    } else if (aName == QLatin1String("idiv")) {
        return BlendMode_ColorBurn;
    } else if (aName == QLatin1String("lbrn")) {
        return BlendMode_LinearBurn;
    } else if (aName == QLatin1String("lite")) {
        return BlendMode_Lighten;
    } else if (aName == QLatin1String("scrn")) {
        return BlendMode_Screen;
    } else if (aName == QLatin1String("div ")) {
        return BlendMode_ColorDodge;
    } else if (aName == QLatin1String("lddg")) {
        return BlendMode_LinearDodge;
    } else if (aName == QLatin1String("over")) {
        return BlendMode_Overlay;
    } else if (aName == QLatin1String("sLit")) {
        return BlendMode_SoftLight;
    } else if (aName == QLatin1String("hLit")) {
        return BlendMode_HardLight;
    } else if (aName == QLatin1String("vLit")) {
        return BlendMode_VividLight;
    } else if (aName == QLatin1String("lLit")) {
        return BlendMode_LinearLight;
    } else if (aName == QLatin1String("pLit")) {
        return BlendMode_PinLight;
    } else if (aName == QLatin1String("hMix")) {
        return BlendMode_HardMix;
    } else if (aName == QLatin1String("diff")) {
        return BlendMode_Difference;
    } else if (aName == QLatin1String("smud")) {
        return BlendMode_Exclusion;
    } else if (aName == QLatin1String("fsub")) {
        return BlendMode_Subtract;
    } else if (aName == QLatin1String("fdiv")) {
        return BlendMode_Divide;
    } else if (aName == QLatin1String("adgl")) {
        return BlendMode_AddGlow;
    } else if (aName == QLatin1String("gldd")) {
        return BlendMode_GlowDodge;
    } else if (aName == QLatin1String("hue ")) {
        return BlendMode_Hue;
    } else if (aName == QLatin1String("sat ")) {
        return BlendMode_Saturation;
    } else if (aName == QLatin1String("colr")) {
        return BlendMode_Color;
    } else if (aName == QLatin1String("lum ")) {
        return BlendMode_Luminosity;
    } else if (aName == QLatin1String("dkCl")) {
        return BlendMode_DarkerColor;
    } else if (aName == QLatin1String("lgCl")) {
        return BlendMode_LighterColor;
    }

    return BlendMode_TERM;
}

} // namespace img
