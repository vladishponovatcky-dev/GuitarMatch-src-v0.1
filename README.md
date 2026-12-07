# Guitar Match

VST3-эффект для FL Studio (Windows): подбирает звук Guitar Rig 6 под гитару из референс-трека.
Guitar Rig загружается внутрь плагина; подбор работает локально, без облака.

- `Source/Core` — отпечаток звука и поиск (без JUCE, тесты: `Tests/test_core.cpp`).
- `Source/FxHost` — загрузка VST3-эффекта внутрь.
- `Source/ToneMatch` — подбор ручек на копии Guitar Rig.
- Сборка: GitHub Actions → артефакт `GuitarMatch-VST3`.
- Как собрать базовые пресеты: `Docs/Base-presets.md`.
