# Unreal debugging

From the project root, run `.\Tools\Test-Mocap.ps1` to check the studio map and performer mesh in the open editor. Use `-Check Controls` to exercise the studio camera. Use `-Check LiveLink` for native capture and `-Check LiveLinkBus` to test transport between two Unreal processes on loopback. The playback checks use the local clip in `Saved/TestClips/`. Runtime checks run offscreen. Open a visible standalone preview only when the user asks to see or play it.
