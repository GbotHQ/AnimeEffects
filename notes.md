LOW PRIORITY: PSD fill layers, add a warning for unsupported layer types to let the user know why their file looks different than in their source program
LOW PRIORITY: depth is a bit awkward with filters, the global depth cant really be respected
LOW PRIORITY: add a Pixelate filter that does bimodal mean, bimodal on luma
LOW PRIORITY: add a bloom/glow filter

Make PSD import use layer IDs for identification in anie rather than names where it makes sense, previously used only names, partially or fully done already I believe. Important for live link.

LOW PRIORITY: Currently meshing thresholds at a pretty arbitrary alpha value, figure out a better scheme for deciding a better alpha value depending on the actual image.

LOW PRIORITY: I have a dataset of PSDs in /home/gambot/Downloads/kemono_psd_1 that are to be used to verify AEs PSD compatibility. Extract the composite layer from the PSDs into PNGs to serve as GT, and in the background render out the same PSDs using AE and verify the correctness. This machine has a GPU and a display.


PROMPT: Review all the uncommitted changes made. Do not just focus on bugs, but architecture, design, and mental model.

PROMPT: I plan to contribute the uncommitted changes, can you prepare a commit, or split them into multiple such that its reviewable and prepared well for the maintainers? Be careful not to accidentally delete anything, you can create a backup if youre unsure.

PROMPT: Critically review the uncommitted changes in preparation of a commit. Dont just look for bugs, also review architecture, mental model, and code quality. Evaluate whether changes are truly the right changes, or just the easy changes. We have a high quality bar, we prioritize the right choices over minimal scope, so be very critical. Address the less ambiguous findings (that dont require my decision).
Unless there are any blockers, prepare a commit, think of what the split should be (if any), message, etc.
Take your time and be thorough, the changes are extensive, make no assumptions, this is not a time sensitive task.
You can use subagents for focused reviews.

PROMPT: Critically review the committed changes in preparation for a PR. Dont just look for bugs, also review architecture, mental model, and code quality. Evaluate whether changes are truly the right changes, or just the easy changes. We have a high quality bar, so be very critical. Address the less ambiguous findings if any (that dont require my decision).
You can use subagents for focused reviews.

PROMPT: Critically review the uncommitted changes in preparation of a commit. Dont just look for bugs, also review architecture, mental model, and code quality. Evaluate whether changes are truly the right changes, or just the easy changes. We have a high quality bar, we prioritize the right choices over minimal scope, so be very critical. Address the less ambiguous findings (that dont require my decision).
Unless there are any blockers, prepare a commit, think of what the split should be (if any), message, etc.
Take your time and be thorough, the changes are extensive, make no assumptions, this is not a time sensitive task.
You can use subagents for focused reviews.

filters are currently very inflexible, they dont have blend modes and have no mechanism for masking, this is artistically limiting

LOW PRIORITY: folders currently dont support normal blend mode, they only support pass-through, and pass-through has broken opacity, it changes per layer opacity instead of the whole folder composite

LOW PRIORITY: "AE renders folder opacity wrong, it uses it to modulate its childrens opacity rather than capturing the FBO before the folder is rendered, rendering it and then blending the temporary FBO with the current one based on folder opacity like other PSD tools do"
Can you verify this claim? Both parts of it. The reference PSD tools would in this case be python psdtools, krita, and gimp.


UNDECIDED: The tool dock should be a floating panel in the top left over the viewport, currently its full height but in 1080p at most only half of it is used, it wastes space.


UNDECIDED: The audio UI is a mess, add new audio track should be a button at the bottom with a plus icon. Removing audio tracks should be on each track as a trash icon.

Create a 5s looping tutorial video that shows in a modal on startup.

UNDECIDED: When no keys are selected, the user should be able to set default easing that is applied to new keys. This might be confusing to the user, there should be some indicator that makes it clear if the user is setting the easing on selected keys, or the default easing.
Examples where this might be confusing is if the user accidentally deselects a key -> changes easing -> is confused why easing didnt change -> users flow is broken. If the inputs got disabled when no key is selected, that would fix the flow, but then wouldnt allow to set default easing. Research what the best way to handle this is.

Onion skinning?



UNDECIDED: A segmented control or dropdown in the timeline to switch between showing the selected layer keys collapsed as a single lane; multiple lanes with multi value properties like position collapsed; multiple lanes with multi value properties expanded. When multiple layers are selected with different options, show none as active.




Publish to flathub.




How does the Auto easing mode apply to FFD and other things that arent single value? I noticed that the quick easing buttons are disabled for selections of most key types like Bone and Pose, Im wondering why, is that because those easing types arent supported for them? I made a big box selection with keyframes of couple of different types in ~/Downloads/AE ForTesting/AnimeEffects/fidohalfanim.anie and clicked the Auto quick easing button, but only keyframes of some types changed.
Graph editor currently doesnt show pose keyframes, this is a big limitation that I believe shouldnt exist. We kind of have a design limitation where bones dont really have a tree, its a single pose keyframe, the design is quite strange and foreign. It doesnt really allow per bone easing or keyframes, but it might have some advantages as well? The pose keyframe is essentially a vector with all the bones. Similarly to how Position is a vector of X and Y. How would this better be handled design wise? I suppose it being a single keyframe might be an ease of use win, but it probably trades flexibility heavily.

UNDECIDED: Change the bone visual, the joints should be a hollow ring and the bone a line going to the next circle down the hierarchy but stopping short by ~4px. Do not choose anything arbitrarily, make sure its designed. 

The easing can use the much cheaper cubic hermite calculation (demonstrated in ~/dev/curves/easing-demo.html) when the tangents are on thirds (always with auto easing). Verify this, scrutinize.

Explore the product design of visual selection as well as posing from ~/dev/Anie2D. Explore UX and HCI. Context is important, its not in vacuum.

Decompile Spine and Live2D, both are java so it should be fairly straightforward. Likely obfuscated, try to find out if there is an older build that is less obfuscated. Where are we lacking product design wise to be as successful as those two.

Add wallpaper engine style pulse filter.
Add a custom GLSL filter. Consider the interface, usually these are done poorly with bad UX, do it better.

In skeletal animation, the way perspective is typically done is with a custom mesh and per vertex weight or at least looser weight painting and a single bone that controls the viewing angle. The issue is that the transform from the bone is linear, just scaled based on the weight, this cannot achieve the same effect as a 3D transform, at steeper angles this drift off. Explore better approaches.

Develop a unity runtime.

Keep track of exported files in an export tab.

Either redesign the filters stack to a broader modifier stack or design a separate modifier stack and modifiers.

Thoughtful.

Add proper weight painting. Heatmap overlay, easy brush size and hardness.

The limitation of bones is that theyre 2D, so for animation it would be nice to get a pseudo-3D model and make that as intuitive as possible. Support painting depth/perspective and bones to use it.

Filters dont seem to apply until keyed. This might be a small bug, or a symptom of bad architecture and might be a deeper refactor.

Blend dropdown was rewritten to QML but has no scrollbar or separators, the latter is a regression.

QMenu has invisible separators. This probably happened when the background token changed. Fix.

The Filters add in properties is missing conventional keyboard controls.

The Filters cards seem to support only one expanded at a time. Should be any number.

Expanding/collapsing a Filter card in the properties panel seems to affect the layout of the header despite the header staying the same height. The headers layout should not shift.

Do we have a global tooltip delay variable somewhere? Hovering over mesh cell size in the properties panel for more than tooltip amount should show the mesh overlay for that node. Also when in text edit mode or while scrubbing, it should show the overlay. Consider whether it should linger for a timer amount before disappearing like tooltips or whether it should disappear instantly it loses hover, text edit, or scrubbing. Also rename the property label to something that makes more sense "Mesh cell" doesnt mean anything and exposes internals. The user knows what a mesh is, but not what a cell is.

Tooltips in the QML UI seem to be unstyled.
In the tools panel the tools buttons have accent active color, but hover seems to be non accent gray?
QML dropdowns seem to reserve a ridiculous amount of space on the right for a scrollbar even if theyre not long enough to be scrollable, and whether they should reserve at all instead of the scrollbar being over is questionable. Also the scrollbar seems to be inset in the popup, which is wrong, its several pixels away from the right edge.
The mask paint tool seems to have a label for what its currently painting with a button that puts a dropdown below the label and then lets the user pick any channel, even ones the layer doesnt have and there is no feedback. The user just paints and nothing happens. Horrible UX, this needs to be rethought.

Weight painting and FFD needs to work with multiselection.

Currently there is no good way to do camera and especially no good way to do perspective camera. Should perspective be first-class? I would argue yes, but we should consider other designs as well. Perspective exists at two levels, at the layer transform, and at the vertex level. Both have to store perspective depth data. Possible cases are a panning camera with parallax on the background, when the pan is limited to a single direction, this is easy enough to do, but anything more complex is hard to do by keying per layer movements and if you have already moving layers, you would have to combine the per layer movements with the parallax movements, which would at least require creating an outer folder for the perspective movement and doing the animation movement itself on the inner folder to be feasible, or an animation layers system. Another case is an object moving across the canvas, instead of doing manual vertex deform perspective, we would want it to just happen. A last case is bone roll, currently bones are purely 2D so animations end up looking flat, that has to be made up for with FFD and other things. Id be curious what to approach to the last one is in FFD. Currently we have no weight painting, so for the vertex case we would need proper weight painting. Local depth testing needs to be based on vertex depth, global depth testing stay unaffected. Our case isnt a traditional perspective camera, so there are likely few difference ways to do the perspective math, both at the layer level and at the vertex level.

Our depth model could be a lot better for animation, currently each layer has explicit depth which means that reordering layers in the tree doesnt change the depth, and if the user creates more layers, it can mess up depth, its not straightforward to insert a layer into the tree. Presumably the user expects the depth to be automatic from the tree but overridable, possibly a integer or float offset. What if a layer has -4 and the layer above it has -5. Which one ends up on top? How do you achieve an exact order with this model, especially if you want to put multiple layers into a specific slot in a specific order? Are numeric offsets the way to do it? I cant think of a visual UI that wouldnt be rough to use. Though numeric offsets are probably rough to use as well.

Animation layers?

At some point figure out interactivity, mouse move around the canvas for perspective, SMA or EMA for smoothness. Click on a character hat to change it to a different hat with particle effects at mouse on click and a scale effect for a smoother looking swap.

When mesh editing, for new vertices keep vertex attribute interpolated until commit. So if the user creates a new vertex and moves it around, the vertex attribute interpolate when the user stops editing rather than on vertex creation.

Currently custom meshes are too manual. Creating a mesh involves manually specifying all vertices and edges. The former makes sense, but the latter not so much. Is there a better approach?

Weight painting needs a way to edit weights at few hand placed points/curves and the rest gets interpolated. Curves should likely be bezier but focused on a workflow that usually doesnt require manual tangents, placing points is more intuitive than tangents. Curves get resampled first, then the interpolation algorithm gets applied. Additive blending. E.g. for perspective painting a characters leg, the leg would start at flat 0, the user selects the points on the outside of the leg to pin them as well as a line going through the leg on the inside. Then the user box selects the inside points, raises them, and then they go with a brush to raise some of the other points. This needs to support interpolation other than just linear.

Reusable rigging. E.g. a vtuber with a fancy eye blink needs to be able to reuse that eyeblink across projects even when the mesh and images are different.

Parametric lineart and outlines. PSD layers or groups with suffixes .L for lineart or .O for outline. Parametrize including handling junctions. Zoom scales thickness with sqrt.


The bone editing story could have a more efficient more modern UX. Currently no multiselection with shift or box select or selection at all. Things that would be nice to have that a proper modern UX would allow: multi select bones -> delete key to delete; multi select bones -> change influence of all of them at once; multi select bones -> drag to move them all at once. What does a modern actually good UX look like? Make sure your design doesnt leave holes.

visual select

mesh preview is missing AA

https://www.youtube.com/shorts/jRXz1dVzqzk
https://www.youtube.com/shorts/rFUpkMQMNsY

Continue with the skeletal influence changes. Be thoughtful and take your time. This is serious professional software, not a prototype.

Timeline needs an auto-key feature like blender.

Reported issues, some may already be fixed, reproduce them, then fix them:
Windows no longer center themselves upon creation, such as the settings dialog or the export dialog
AnimeEffects crashes on exit
Unable to open any projects due to refresh mask target
SRT and most gizmos rubber-bands and in effect disallows the use of the feature
Graph is temperamental to use as it sometimes doesn't update probably, i don't know the cause yet
Double clicking a folder should expand it not enable the rename option
Gif export only palettizes once and thus messes up the colours, it should palettize on every frame  (something like  -lavfi split[v],palettegen,[v]paletteuse although there are a lot of methods to not mess up the colors)
FFD crashes on ffd_task.cpp, haven't investigated this
When it doesn't crash FFD doesn't work properly due to a similar issue to the SRT mentioned previously
Baking for weight painting should occur automatically when the user attempts to use the brush
Default values for various sliders are too low and make the tool not work properly
Mask painting does not seem to work (maybe still WIP?)
On mask deletion the icon on the tree should disappear, it doesn't as just deleting the mask does not trigger a signal for the tree to update
Assets menu should be alongside the other icons (like show mesh, rotate, etc) and not in the preferences menu.
Assets menu should use same thumbnail logic as the timeline tree
+ and - icons for the bone editor are not the same color as the rest of the set, making it seem unavailable
Exporter should allow advanced export where you at least pick the format you want from a list
On open autosave crashes the app, I would wager due to the mask issue from before
Crash on TimeLineUtil.cpp on line 642, haven't investigated this
If possible the audio from the audio player and its settings should be added to the project file, my implementation was rushed but there is a serializer available for all parameters.
Graph doesn't show smooth curves on linear easing sometimes and instead it has a staircase effect when the distance between the keys is low and other times i don't have a reason for just yet
Timeline doesn't allow override for keys with different easings when selected
Exporter should show estimated file size
Some other stuff I want to revamp later
