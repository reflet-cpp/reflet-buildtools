<p align="right">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/assets/reflet-buildtools-wordmark-dark.svg" />
    <img align="left" src="docs/assets/reflet-buildtools-wordmark-light.svg" width="290" height="44" alt="Reflet Buildtools" />
  </picture>
  <br />
  <a href="README.md">English</a>, Русский
</p>

<br clear="both" />

<div align="right">

[![CI](https://github.com/reflet-cpp/reflet-buildtools/actions/workflows/ci.yml/badge.svg)](https://github.com/reflet-cpp/reflet-buildtools/actions/workflows/ci.yml)
[![OpenSSF Scorecard](https://api.scorecard.dev/projects/github.com/reflet-cpp/reflet-buildtools/badge)](https://scorecard.dev/viewer/?uri=github.com/reflet-cpp/reflet-buildtools)
[![C++23](https://img.shields.io/badge/C%2B%2B-23-blue.svg)](https://en.cppreference.com/w/cpp/23)
[![CMake](https://img.shields.io/badge/CMake-3.25%2B-064F8C?logo=cmake)](https://cmake.org/)
[![Platforms](https://img.shields.io/badge/Platforms-Linux%20%7C%20Windows%20%7C%20macOS-lightgrey.svg)](#поддерживаемые-платформы)
[![License](https://img.shields.io/badge/License-Apache_2.0-blue.svg)](LICENSE)

</div>

**Reflet Buildtools** поставляет два кроссплатформенных исполняемых файла на C++23 для приложений **Reflet**: `reflet` — CLI разработчика для создания проектов, работы со шрифтами и ресурсами, синхронизации китов, сборки и OTA-патчей; и `refletc` — компилятор времени сборки для снижения и пакетной компиляции шейдеров, встраивания файлов, шрифтов и атласов изображений, сборки `.fmts` и упаковки `.fpak`. Оба бинарника используют общую библиотеку компилятора без дублирования логики.

## Быстрый старт

Соберите и протестируйте `reflet` и `refletc` с пресетом `release`:

```bash
git clone --recursive https://github.com/reflet-cpp/reflet-buildtools.git
cd reflet-buildtools

cmake --preset release
cmake --build --preset release --parallel
ctest --preset release --output-on-failure
```

Исполняемые файлы: `build/release/bin/reflet` и `build/release/bin/refletc` (`.exe` на Windows).

### Сборка только компилятора (`refletc`)

Чтобы собрать только `refletc` без зависимостей CLI (`toml++`, `CLI11`, `PlatformFolders` и встроенного заголовка `ota_wire.h`), используйте `-DREFLET_BUILD_COMPILER_ONLY=ON` или пресет `compiler-release`:

```bash
cmake --preset compiler-release
cmake --build --preset compiler-release --parallel
ctest --preset compiler-release --output-on-failure
```

Исполняемый файл: `build/compiler-release/bin/refletc` (`.exe` на Windows). Для Windows и macOS предусмотрены пресеты `compiler-windows-msvc`, `windows-msvc`, `compiler-macos-arm64`, `compiler-macos-x64`, `macos-arm64` и `macos-x64`.

## Android-рантайм и плагин Gradle

Интеграция для Android находится в `android/` и публикуется в Maven Central под группой `io.github.reflet-cpp`:

- **`android/runtime`** — `io.github.reflet-cpp:reflet-android` (Kotlin AAR с `RefletActivity`, мостами платформы и `consumer-rules.pro`).
- **`android/gradle-plugin`** — `io.github.reflet-cpp:reflet-gradle-plugin` и маркер плагина `io.github.reflet-cpp.android` (Java 17 Gradle-плагин с KeepSync-синхронизацией JNI/R8 и поддержкой герметичного кеша).

## Миграции, обновления и герметичный кеш

`reflet` поддерживает миграцию схем (`reflet migrate`), обновление проекта и инструментов (`reflet upgrade`), фиксацию зависимостей (`[[dependencies]]` и `reflet.lock`), а также герметичное хранение тулчейнов внутри проекта через `--local-cache` или `[toolchain] storage = "project"`.

## Поддерживаемые платформы

- **Linux** — `x86_64`, `arm64`
- **Windows** — `x86_64` (MSVC)
- **macOS** — `arm64`, `x86_64`

Готовые архивы релизов содержат бинарники `reflet` и `refletc` для перечисленных платформ вместе с контрольными суммами SHA-256.

## Документация

Полный список руководств — в [индексе документации](docs/README.md).

- **Старт и справочник:** [проекты и платформы](docs/projects-and-platforms.md), [команды](docs/commands.md) и [архитектура](docs/architecture.md).
- **Шрифты и ассеты:** [шрифты](docs/fonts.md) и [ассеты и иконки](docs/assets-and-icons.md).
- **Киты, шейдеры и схемы:** [киты и реестр](docs/kits-and-registry.md), [шейдеры и компилятор](docs/shaders-and-compiler.md) и [схемы](docs/schemas.md).
- **Дистрибуция:** [OTA и упаковка](docs/ota-and-packaging.md).

## Лицензия

Reflet Buildtools распространяется под лицензией [Apache License 2.0](LICENSE). Встроенные и подключаемые зависимости в `third_party/` сохраняют собственные лицензии.
