## What this does

- Updates the Android port from alpha8 to upstream Fugue 0.6.0 while retaining Android-specific client integration.
- Keeps the Android package separate for testing.

## Why it's good

The Android port receives upstream fixes and improvements without dropping its platform-specific lifecycle, WebView, input, gamepad, or audio-focus support.

## How it was tested

- Desktop build and portable automated tests passed; environment-dependent compact screenshots were skipped.
- Built and verified an arm64 test APK and checked its launch configuration against alpha8.
- No Android device was connected, so an on-device launch remains unverified.
