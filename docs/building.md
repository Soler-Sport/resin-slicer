# Сборка из исходников

Ядро (`rs_core`), `rs_cli` и тесты ядра собираются любым компилятором C++17 без сторонних библиотек. Программе с
окном нужен Qt 6.8 (Core, Gui, Widgets, OpenGLWidgets, Network, Svg; вне Windows ещё WebEngineWidgets). Импорт STEP
включается сам, если CMake находит OpenCASCADE (на Linux проверялась 7.9), без него сборка та же, только без STEP.

Готовые конфигурации лежат в `CMakePresets.json` (`cmake --list-presets`):

| Пресет | Папка | Что собирает |
|---|---|---|
| `linux-release` | `build/` | программу, `rs_cli`, `rs_send` и все тесты, Release; это та сборка, которую пакует `packaging/linux/package.sh` |
| `linux-debug` | `build_debug/` | то же в Debug с AddressSanitizer и UBSan |
| `core` | `build_core/` | ядро, `rs_cli` и тесты ядра без Qt (так собирает CI в `test:linux`) |

У каждого пресета есть одноимённые пресеты сборки и тестов.

## Linux

Нужны GCC 11+ или Clang 14+, CMake 3.21+ и Ninja.

**Arch.** Qt из репозиториев подходит:

```bash
sudo pacman -S --needed base-devel cmake ninja qt6-base qt6-svg qt6-webengine
sudo pacman -S --needed opencascade   # по желанию: импорт STEP
```

**Ubuntu, Debian.** Qt в репозиториях старше 6.8, поэтому Qt ставится так же, как в CI (`.gitlab-ci.yml`,
`build:linux`): через aqtinstall в домашнюю папку.

```bash
sudo apt install build-essential cmake ninja-build python3-pip libgl1-mesa-dev libegl1-mesa-dev \
  libxkbcommon-x11-0 libxcb-cursor0 libxcb-icccm4 libxcb-image0 libxcb-keysyms1 libxcb-randr0 \
  libxcb-render-util0 libxcb-shape0 libxcb-xinerama0 libnss3 libxkbfile1 libxi6
pip3 install aqtinstall==3.3.0
python3 -m aqt install-qt linux desktop 6.8.3 linux_gcc_64 -m qtwebengine qtwebchannel qtpositioning -O ~/Qt
```

Полный список пакетов, с которым проходит CI на Ubuntu 22.04, — в `before_script` джобы `build:linux`.

**Сборка и тесты:**

```bash
cmake --preset linux-release                                  # Qt из системы (Arch)
cmake --preset linux-release -DCMAKE_PREFIX_PATH="$HOME/Qt/6.8.3/gcc_64"   # Qt из aqt
cmake --build --preset linux-release
QT_QPA_PLATFORM=offscreen ctest --preset linux-release        # тесты окна идут и без экрана
./build/bin/resin_slicer
```

Программа читает принтеры, поддержки, языки и шрифты из папок рядом с собой (`build/bin/printers` и т. д.),
сборка копирует их туда сама. Чтобы не писать путь к Qt каждый раз, его можно положить в свой
`CMakeUserPresets.json` (он в `.gitignore`):

```json
{
  "version": 3,
  "configurePresets": [
    { "name": "my", "inherits": "linux-release", "cacheVariables": { "CMAKE_PREFIX_PATH": "$env{HOME}/Qt/6.8.3/gcc_64" } }
  ],
  "buildPresets": [{ "name": "my", "configurePreset": "my" }],
  "testPresets": [{ "name": "my", "configurePreset": "my", "output": { "outputOnFailure": true } }]
}
```

**Пакеты.** После сборки `linux-release` с Qt из aqt:

```bash
QT_DIR="$HOME/Qt/6.8.3/gcc_64" bash packaging/linux/package.sh
```

Скрипт скачивает linuxdeploy и nfpm в `.packaging-tools/` и кладёт в корень репозитория AppImage, .deb, .rpm и
пакет Arch с именами `resin-slicer-dev-*`. Без переменной `CHANNEL` он ничего не выгружает.

## Windows

Нужны Visual Studio 2022 Build Tools, CMake, Ninja и Qt 6.8.3 `msvc2022_64` в `C:\Qt` (без Qt соберутся ядро,
`rs_cli` и тесты); OpenCASCADE для STEP берётся из `C:\Tools\occt-8.0.2`, если он там есть.

```bat
build_msvc.bat          rem конфигурация + сборка + тесты (результат в build\bin)
```
