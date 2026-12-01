# Body tracking models

Unreal runs these MediaPipe Pose models through NNE DirectML. OpenCV Zoo distributes the March 2023 ONNX versions under Apache License 2.0. Each model's upstream license is included beside the weights.

| File | Upstream distribution | License | Bytes | SHA-256 |
| --- | --- | --- | ---: | --- |
| `person_detection_mediapipe_2023mar.onnx` | [Person detector, OpenCV Zoo](https://huggingface.co/opencv/person_detection_mediapipe/tree/531b6da87204aa40aa5cc680b4d032dd09b5055e) | [Apache 2.0](LICENSE.person_detection_mediapipe) | 11,990,159 | `47fd5599d6fa17608f03e0eb0ae230baa6e597d7e8a2c8199fe00abea55a701f` |
| `pose_estimation_mediapipe_2023mar.onnx` | [Pose landmarks, OpenCV Zoo](https://huggingface.co/opencv/pose_estimation_mediapipe/tree/8cd55743af63a8578effaf144a68cb58f6450fe9) | [Apache 2.0](LICENSE.pose_estimation_mediapipe) | 5,557,238 | `9d89c599319a18fb7d2e28451a883476164543182bafca5f09eb2cf767ed2f3f` |
