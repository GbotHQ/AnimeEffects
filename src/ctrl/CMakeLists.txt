project(ctrl)
ae_enable_warnings()

add_library(${PROJECT_NAME}
    ../XC.h
    ../XCAssert.h
    ../XCReport.h
    ../XCType.h
    BoneEditMode.h
    BoneEditor.cpp BoneEditor.h
    BoneParam.h
    AssignPixels.h
    Brush.cpp Brush.h
    BrushLimits.h
    BrushRing.cpp BrushRing.h
    MaskEditor.cpp MaskEditor.h
    MaskParam.h
    CmndName.cpp CmndName.h
    Driver.cpp Driver.h
    DriverResources.cpp DriverResources.h
    ExportTarget.cpp ExportTarget.h
    # The export engine: spec -> plan -> job. It is a subdirectory of the ctrl
    # target (not a separate library) because the planner it speaks to is
    # ctrl::ExportTarget and a separate library would have to link ctrl back.
    export/AudioTimeline.cpp export/AudioTimeline.h
    export/CapController.cpp export/CapController.h
    export/EncoderOptions.cpp export/EncoderOptions.h
    export/EncoderSink.h
    export/ExportJob.cpp export/ExportJob.h
    export/ExportPlanner.cpp export/ExportPlanner.h
    export/ExportRenderer.cpp export/ExportRenderer.h
    export/ExportTypes.cpp export/ExportTypes.h
    export/ExportVerifier.cpp export/ExportVerifier.h
    export/FrameStore.cpp export/FrameStore.h
    export/GifSink.cpp export/GifSink.h
    export/OutputTransaction.cpp export/OutputTransaction.h
    export/SequenceSink.cpp export/SequenceSink.h
    export/StillSink.cpp export/StillSink.h
    export/VideoSink.cpp export/VideoSink.h
    # GENERATED (scripts/i18n/gen_export_targets_i18n.py): the table's user-visible
    # strings as QT_TRANSLATE_NOOP, because lupdate cannot read a data file.
    ExportTargetStrings.h
    FFDEditor.cpp FFDEditor.h
    FFDParam.h
    GraphicStyle.h
    IEditor.h
    ImageFileLoader.cpp ImageFileLoader.h
    KeyBinding.cpp KeyBinding.h
    MeshEditor.cpp MeshEditor.h
    MeshParam.h
    Painter.cpp Painter.h
    PoseEditMode.h
    PoseEditor.cpp PoseEditor.h
    PoseParam.cpp PoseParam.h
    ProjectLoader.cpp ProjectLoader.h
    ProjectSaver.cpp ProjectSaver.h
    ProjectThumbnail.cpp ProjectThumbnail.h
    SRTEditor.cpp SRTEditor.h
    SRTParam.h
    ScopedModifier.h
    System.cpp System.h
    TimeLineEditor.cpp TimeLineEditor.h
    TimeLineRow.cpp TimeLineRow.h
    TimeLineUtil.cpp TimeLineUtil.h
    # The Inspector's shared, widget-free property engine: one plan/batch/
    # session path used by single- and multi-target edits alike.
    prop/PropertyDefinition.cpp prop/PropertyDefinition.h
    prop/PropertyRead.cpp prop/PropertyRead.h
    prop/PropertyBatch.cpp prop/PropertyBatch.h
    prop/PropertyLiveSession.cpp prop/PropertyLiveSession.h
    prop/StructuralActions.cpp prop/StructuralActions.h
    TreeActions.cpp TreeActions.h
    ToolType.h
    UILog.h
    UILogType.h
    UILogger.h
    bone/bone_AssignInfluence.h
    bone/bone_BakeWeights.cpp bone/bone_BakeWeights.h
    bone/bone_BindNodesMode.cpp bone/bone_BindNodesMode.h
    bone/bone_CreateMode.cpp bone/bone_CreateMode.h
    bone/bone_DeleteBone.cpp bone/bone_DeleteBone.h
    bone/bone_DeleteMode.cpp bone/bone_DeleteMode.h
    bone/bone_DuplicateBone.h
    bone/bone_Focuser.cpp bone/bone_Focuser.h
    bone/bone_GeoBuilder.cpp bone/bone_GeoBuilder.h
    bone/bone_IMode.h
    bone/bone_InfluenceMode.cpp bone/bone_InfluenceMode.h
    bone/bone_IkMode.cpp bone/bone_IkMode.h
    bone/bone_KeyOwner.cpp bone/bone_KeyOwner.h
    bone/bone_RenameBone.h
    bone/bone_SetIkConstraint.h
    bone/bone_SetIkPoleTarget.h
    bone/bone_ReparentBone.h
    bone/bone_SetCopyRotation.h
    bone/bone_SetRotateLimit.h
    bone/bone_SetRestTransform.h
    bone/bone_SetBoneEnvelope.h
    bone/bone_MoveBone.h
    bone/bone_MeshWeightRemap.cpp bone/bone_MeshWeightRemap.h
    bone/bone_MoveJointMode.cpp bone/bone_MoveJointMode.h
    bone/bone_NodeSelector.cpp bone/bone_NodeSelector.h
    bone/bone_Notifier.cpp bone/bone_Notifier.h
    bone/bone_PaintInflMode.cpp bone/bone_PaintInflMode.h
    bone/bone_PaintWeightsMode.cpp bone/bone_PaintWeightsMode.h
    bone/bone_PushNewPoses.h
    bone/bone_PushNewTopPoses.h
    bone/bone_Renderer.cpp bone/bone_Renderer.h
    bone/bone_RigRow.h
    bone/bone_RigVariantCommands.h
    bone/bone_Target.h
    bone/bone_WeightCommands.cpp bone/bone_WeightCommands.h
    bone/bone_WeightHeatmap.cpp bone/bone_WeightHeatmap.h
    bone/bone_WeightState.cpp bone/bone_WeightState.h
    bone/bone_WeightTargets.cpp bone/bone_WeightTargets.h
    ffd/ffd_BrushMode.cpp ffd/ffd_BrushMode.h
    ffd/ffd_DragMode.cpp ffd/ffd_DragMode.h
    ffd/ffd_IMode.h
    ffd/ffd_KeyOwner.cpp ffd/ffd_KeyOwner.h
    ffd/ffd_MoveVertices.cpp ffd/ffd_MoveVertices.h
    ffd/ffd_PositionsCommand.cpp ffd/ffd_PositionsCommand.h
    ffd/ffd_Selection.cpp ffd/ffd_Selection.h
    ffd/ffd_Space.cpp ffd/ffd_Space.h
    ffd/ffd_Target.cpp ffd/ffd_Target.h
    ffd/ffd_Task.cpp ffd/ffd_Task.h
    ffd/ffd_TaskResource.cpp ffd/ffd_TaskResource.h
    mesh/mesh_CreateMode.cpp mesh/mesh_CreateMode.h
    mesh/mesh_DeleteMode.cpp mesh/mesh_DeleteMode.h
    mesh/mesh_Focuser.cpp mesh/mesh_Focuser.h
    mesh/mesh_IMode.h
    mesh/mesh_KeyOwner.cpp mesh/mesh_KeyOwner.h
    mesh/mesh_MeshAccessor.cpp mesh/mesh_MeshAccessor.h
    mesh/mesh_Notifier.cpp mesh/mesh_Notifier.h
    mesh/mesh_Renderer.cpp mesh/mesh_Renderer.h
    mesh/mesh_SplitMode.cpp mesh/mesh_SplitMode.h
    mesh/mesh_Target.h
    mesh/mesh_VtxMover.h
    pose/pose_BoneDynamics.cpp pose/pose_BoneDynamics.h
    pose/pose_DrawBoneMode.cpp pose/pose_DrawBoneMode.h
    pose/pose_ErasePoseMode.cpp pose/pose_ErasePoseMode.h
    pose/pose_IMode.h
    pose/pose_KeyOwner.cpp pose/pose_KeyOwner.h
    pose/pose_PresetCommands.h
    pose/pose_SkeletonVariantCommand.h
    pose/pose_RigidBone.cpp pose/pose_RigidBone.h
    pose/pose_RotateBone.h
    pose/pose_ScaleBoneMode.cpp pose/pose_ScaleBoneMode.h
    pose/pose_RotateBones.cpp pose/pose_RotateBones.h
    pose/pose_Target.h
    pose/pose_TransBoneMode.cpp pose/pose_TransBoneMode.h
    pose/pose_TranslateBoneMode.cpp pose/pose_TranslateBoneMode.h
    pose/pose_TransformBoneMode.cpp pose/pose_TransformBoneMode.h
    srt/srt_CentroidMode.cpp srt/srt_CentroidMode.h
    srt/srt_CentroidMover.cpp srt/srt_CentroidMover.h
    srt/srt_AffineGesture.cpp srt/srt_AffineGesture.h
    srt/srt_AffineSolve.cpp srt/srt_AffineSolve.h
    srt/srt_ContentBounds.cpp srt/srt_ContentBounds.h
    srt/srt_FocusType.h
    srt/srt_GroupSymbol.cpp srt/srt_GroupSymbol.h
    srt/srt_GroupTransformGesture.cpp srt/srt_GroupTransformGesture.h
    srt/srt_GestureEvents.h
    srt/srt_GroupTransformMode.cpp srt/srt_GroupTransformMode.h
    srt/srt_IMode.h
    srt/srt_KeyOwner.cpp srt/srt_KeyOwner.h
    srt/srt_MovePosition.cpp srt/srt_MovePosition.h
    srt/srt_TargetRoots.cpp srt/srt_TargetRoots.h
    srt/srt_ValueCommands.h
    srt/srt_MoveMode.cpp srt/srt_MoveMode.h
    srt/srt_Symbol.cpp srt/srt_Symbol.h
    time/time_Current.cpp time/time_Current.h
    time/time_Marquee.cpp time/time_Marquee.h
    time/time_Selection.cpp time/time_Selection.h
    time/time_Renderer.cpp
    time/time_BodyModel.cpp time/time_BodyModel.h
    time/time_Scaler.cpp time/time_Scaler.h
    # The animation graph overlay: a widget-free geometry/sampling model
    # (ctrl/graph) with the editor object the Driver draws and drives.
    graph/graph_Channel.cpp graph/graph_Channel.h
    graph/graph_Scaler.cpp graph/graph_Scaler.h
    graph/graph_Geometry.h
    graph/graph_Curve.cpp graph/graph_Curve.h
    # Proportional keys: the authoring-only fractional positions between
    # absolute keys (a widget-free solver over core::TimeLine).
    proportional/prop_Keys.cpp proportional/prop_Keys.h
    GraphEditor.cpp GraphEditor.h
)
target_include_directories(${PROJECT_NAME} PUBLIC
    ..
)

target_compile_definitions(${PROJECT_NAME} PUBLIC
    AE_MAJOR_VERSION=1
    AE_MICRO_VERSION=1
    AE_MINOR_VERSION=7
    USE_GL_CORE_PROFILE
)

target_link_libraries(${PROJECT_NAME} PUBLIC
    Qt::Core
    Qt::Widgets
    Qt::Gui
    Qt::OpenGL
    Qt::Xml
    Qt::Svg
    cmnd
    core
    gl
    img
    thr
    util
    media
        pugixml
)

# brush-core is a PUBLIC dependency of this library's own public header: ctrl/Brush.h
# declares a brush::Dial member (the size/hardness drag is the library's law with this
# tree's unit), so every translation unit that includes the header needs its include
# directory and the static library - not just the ones in this directory. A consumer that
# compiles ctrl/Brush.h WITHOUT linking ctrl states the dependency itself:
# tests/brush_stroke, tests/tool_view_model and tests/tools_panel do.
target_link_libraries(${PROJECT_NAME} PUBLIC brush-core::brush_core)

# This library's prelude (top-level CMakeLists.txt, ae_app_pch()). The project headers
# a bulk of these TUs include by name or reach from their own: the document's front
# door, the two types an editor is built on (TimeKeyExpans, Skeleton), the command
# name table every undoable edit uses, the one macro that makes a gesture one command,
# and the GL entry point.
ae_app_pch(${PROJECT_NAME}
    core/Project.h
    core/TimeKeyExpans.h
    core/TimeLine.h
    core/Skeleton.h
    cmnd/ScopedMacro.h
    ctrl/CmndName.h
    gl/Global.h
)
