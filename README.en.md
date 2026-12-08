# Keshin2D for M5Stack

This firmware ports Keshin2D's 2D character rendering to the M5Stack StopWatch and CoreS3-based StackChan. [Original Keshin2D repository (rotejin/Keshin2D)](https://github.com/rotejin/Keshin2D)

[日本語](README.md) | English

Chiwa, Airogu, and Kurage support the automatic demo, finger tracking, 26 expressions, acting performances, hand gestures, chibi transformations, and hair colors. [Keshin2D v0.2.0](https://github.com/rotejin/Keshin2D/releases/tag/v0.2.0)

## Hardware demos

### StopWatch

https://github.com/user-attachments/assets/d4d53458-e53c-4231-86b6-7841db7e10d1

### StackChan (CoreS3)

https://github.com/user-attachments/assets/a6cf421d-e6f2-438d-8b21-0504b7ee95ce

### Acting demos

**StackChan (CoreS3)**

https://github.com/user-attachments/assets/87ced51a-f920-4d1c-af85-acd57f679e15

**StopWatch**

https://github.com/user-attachments/assets/13b0787f-9dc1-4b29-9b6e-ac7e75e74d23

## Supported devices and installation

Prebuilt firmware and flashing instructions are available on the release page. [GitHub Releases](https://github.com/Corvelis/keshin2d-m5stack/releases)

### Build and flash from source

1. Install PlatformIO Core. [Installation guide](https://docs.platformio.org/en/latest/core/installation/index.html)
2. Download this repository and open a terminal in the project folder.
3. Connect your device with a USB data cable and run the matching command.

| Device | Upload command |
| --- | --- |
| M5Stack StopWatch | `pio run -e stopwatch -t upload` |
| CoreS3-based StackChan or M5Stack CoreS3 | `pio run -e cores3 -t upload` |

Uploading also updates the bootloader and partition table. Back up your current firmware and data and check how to restore them if you want to keep them. To build for both devices, run `pio run`.

## Controls

Chiwa starts in Demo mode. Touch the character to enter Live mode. The head and eyes follow your finger, and the character looks around gently after you lift your finger.

| Action | Touchscreen | StopWatch buttons | StackChan rear sensor |
| --- | --- | --- | --- |
| Switch between Demo and Live | Tap the left `Demo` / `Live` button | Press the yellow button briefly | — |
| Change the expression | Tap the right `Face` / expression button | Press the blue button once | — |
| Switch characters | Hold the right `Face` / expression button | Press the blue button twice quickly | Tap once |

Changing the expression enters Live mode. You can switch characters in either mode.

### Acting performances

Hold the on-screen `Demo` / `Live` button or the yellow button on the StopWatch to open the acting menu. Tap a performance to play it. The previous mode resumes when it ends. Touch the character to interrupt the performance and switch to finger tracking.

Choose from `Close-up`, `Smug`, `Peek`, `Cry`, `Shock`, `Rage`, `Wave`, and `Raise hand`. [Keshin2D v0.2.0](https://github.com/rotejin/Keshin2D/releases/tag/v0.2.0) · [Keshin2D Lab](https://github.com/rotejin/Keshin2D-lab)

| Entry | Action |
| --- | --- |
| `Transform` / `Return form` | Switch between the regular and chibi forms using the top button |
| `Hands` | Play one of 13 gestures, including peace signs and finger hearts, or the silent microphone performance in `Sing demo`. Use `Next` / `Previous` to change pages |
| `Hair color` | Change the hair and eyebrow colors. Select `Original` to restore them |

## License

The firmware code and Airogu's original artwork are available under the MIT License. [MIT License](LICENSE)

The regular and chibi Chiwa and Kurage models and the hand artwork use MIT-licensed assets from rotejin's Keshin2D. [Asset license](assets/chiwa/LICENSE) · [Third-party notices](THIRD_PARTY_NOTICES.en.md)
