# MoCapSandbox

Open `MoCapSandbox.uproject` in Unreal Engine 5.8 on Windows. The editor and game start in `/Game/Studio/Lvl_Studio`. Press Play to enter the studio camera. Hold the right mouse button to look around, use WASD to fly, Q/E to move down or up, and the mouse wheel to change speed.

## Body capture

Open the Unreal console during play and enter one of these commands.

| Source | Command |
| --- | --- |
| Webcam | `mocap.Start manny camera:0` |
| Recorded clip | `mocap.Start manny video:Saved/TestClips/squat_test1.avi` |
| Existing Live Link subject | `mocap.Start manny subject:CameraBody` |

The performer stands at the studio's capture mark. In **Window → Virtual Production → Live Link**, select **CameraBody** under **Camera Body** to inspect the stream. To receive it in another Unreal editor, enable **Rebroadcast Subject** on the sender and choose **Add Source → Message Bus Source → LiveLink Rebroadcast** on the receiver. Use `mocap.Stop` before changing inputs. You can substitute a compatible skeletal mesh object path for `manny`, or use `metahuman` with the MetaHuman Creator plugin enabled.

Capture, preprocessing and inference run in C++ with Unreal’s OpenCV and NNE DirectML plugins. The two ONNX weights and their distribution licenses live in [Model](Model/README.md). Recorded clips stay local under `Saved/`.
