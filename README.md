# MoCapSandbox

Open `MoCapSandbox.uproject` in Unreal Engine 5.8 on Windows. The editor and game start in `/Game/Studio/Lvl_Studio`. Press Play to enter the studio camera. Hold the right mouse button to look around, use WASD to fly, Q/E to move down or up, and the mouse wheel to change speed.

## Body capture

`Lvl_Studio` contains a placed `BP_StudioMetaHuman` character at the capture mark. Its C++ parent, `AStudioMetaHuman`, holds the MetaHuman identity body and face in a T-pose. The base of its 160 cm character capsule and the soles of its feet sit on the stage. Selecting `metahuman` for capture animates the placed body and face. Stopping capture restores the T-pose.

Open the Unreal console during play and enter one of these commands.

| Source | Command |
| --- | --- |
| Webcam | `mocap.Start manny camera:0` |
| Recorded clip | `mocap.Start manny video:Saved/TestClips/squat_test1.avi` |
| MetaHuman jump | `mocap.Start metahuman video:Saved/TestClips/youtube_jump.avi` |
| Existing Live Link subject | `mocap.Start manny subject:CameraBody` |

The four local camera-input excerpts are `youtube_jump.avi`, `youtube_breaking.avi`, `youtube_popping.avi`, and `youtube_running.avi` under `Saved/TestClips/`. Use any of them in the MetaHuman jump command above. The player decodes frames at the clip's frame rate and feeds them to the same person detector and pose estimator as the webcam.

The performer stands at the studio's capture mark. In **Window → Virtual Production → Live Link**, select **CameraBody** under **Camera Body** to inspect the stream. To receive it in another Unreal editor, enable **Rebroadcast Subject** on the sender and choose **Add Source → Message Bus Source → LiveLink Rebroadcast** on the receiver. Use `mocap.Stop` before changing inputs. You can substitute a compatible skeletal mesh object path for `manny`, or use `metahuman` with the MetaHuman Creator plugin enabled.

Capture, preprocessing and inference run in C++ with Unreal’s OpenCV and NNE DirectML plugins. The two ONNX weights and their distribution licenses live in [Model](Model/README.md). Recorded clips stay local under `Saved/`.

For foot contact, use a fixed camera with the floor and both feet visible. Start with the performer on the floor so the tracker can establish the support height. Native video and webcam capture use image landmarks to estimate jump clearance. The solver places the lowest ankle or toe sole point on the stage during foot support and also considers hand and knee support for floorwork. Raw hip-relative UDP input has no image-space floor reference.

To measure a local clip, run `.\Tools\Test-Mocap.ps1 -Check Grounding -Body MetaHuman -Clip Saved/TestClips/youtube_jump.avi -ExpectFlight`. The check measures sole heights on the visible mesh over one complete playback pass. With `-ExpectFlight` it also verifies takeoff followed by touchdown. The local clips and their source credits are in `Saved/TestClips/`.
