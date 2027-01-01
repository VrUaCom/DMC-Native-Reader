# Components only the Android package has

The other third-party components are listed in `NOTICE.md`; their texts lie beside this file. FFmpeg's licence text is
`FFmpeg-LGPL-2.1.txt`, as in its 7.1.1 source release.

- **ARCore SDK** 1.48.0 (`com.google.ar:core`, unmodified: `libarcore_sdk_c.so`, `libarcore_sdk_jni.so` and its Java
  classes), Google LLC. Governed by the ARCore Additional Terms of Service:
  https://developers.google.com/ar/develop/terms
  Following your steps uses it, when turned on: walking with the camera, the phone as the camera in your hand, the headset.
  This application runs on Google Play Services for AR (ARCore),
  https://play.google.com/store/apps/details?id=com.google.ar.core, which is provided by Google and governed by the
  Google Privacy Policy, https://policies.google.com/privacy. Use of ARCore is subject to the Google Terms of Service,
  https://policies.google.com/terms, and that policy.
- **AndroidX Annotation** 1.3.0 (`androidx.annotation:annotation`, brought by ARCore, unmodified), The Android Open
  Source Project. Apache License 2.0: `Apache-2.0.txt`.
- **libc++ and libc++abi** of the Android NDK (LLVM), linked statically into `libdmcviewer.so`. Apache License 2.0 with
  LLVM Exceptions, older parts under the University of Illinois/NCSA and MIT licences: `LLVM-libcxx.txt`.
