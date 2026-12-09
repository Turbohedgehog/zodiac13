# Сборка Zodiac 13

Все команды ниже запускаются из корня репозитория. Для сборки на ПК и в Debian под Termux используется `make.py`. Для APK есть [отдельная инструкция](docs/android-local-toolchain.md).

## Подготовка на ПК

Понадобятся Git, Python 3, CMake и компилятор с поддержкой C++23. На Windows откройте Developer PowerShell for Visual Studio с инструментами C++. На Linux используйте GCC или Clang. Если установлен Ninja, `make.py` выберет его при первой конфигурации каталога сборки.

Подготовьте vcpkg его скриптом `bootstrap-vcpkg.sh` на Linux или `bootstrap-vcpkg.bat` на Windows. Переменная `VCPKG_ROOT` должна указывать на корень vcpkg. Если она уже экспортируется при запуске оболочки, дополнительная настройка не нужна.

```bash
export VCPKG_ROOT="$HOME/vcpkg"
```

```powershell
$env:VCPKG_ROOT = 'C:\src\vcpkg'
```

При первой конфигурации CMake установит зависимости из `vcpkg.json`. На Linux для графической сборки нужны системные заголовки, перечисленные в [заметках по Debian](.claude/skills/build-and-test/references/proot.md#system-packages-the-first-configure-needs).

## Сборка, тесты и запуск

| Что сделать | Команда |
| --- | --- |
| Собрать Debug в `build/` и `bin/`, установить в `install/` | `python3 make.py -b` |
| Собрать Release в `build-release/` и `bin-release/` | `python3 make.py -br` |
| Запустить тесты готовой Debug-сборки | `python3 make.py -b -t` |
| Запустить тесты готовой Release-сборки | `python3 make.py -t` |
| Запустить игру | `python3 z13.py --game` |
| Запустить игру из Release-сборки | `python3 z13.py --game --release` |

На Windows используйте `py -3` вместо `python3`. Флаг `-t` запускает только тесты, даже в сочетании с `-b`. Сначала выполните сборку отдельной командой. Команда `make.py` без аргументов собирает Release.

Флаг `-j N` задаёт число параллельных задач сборки, `--bench` включает бенчмарки, а `--profile` включает зоны Tracy. Полный список флагов показывает `python3 make.py --help`.

## Debian под Termux

В Termux запустите `termux-wake-lock`, затем войдите в Debian через `proot-distro login debian` под своим пользователем. В Debian установите инструменты сборки и [системные пакеты для портов vcpkg](.claude/skills/build-and-test/references/proot.md#system-packages-the-first-configure-needs).

```bash
export VCPKG_FORCE_SYSTEM_BINARIES=1
export VCPKG_MAX_CONCURRENCY=2
python3 make.py -b -j3
python3 make.py -b -t
```

`-j3` ограничивает параллелизм сборки проекта, а `VCPKG_MAX_CONCURRENCY=2` отдельно ограничивает сборку зависимостей. Первая сборка и обновление vcpkg могут занять несколько часов. По завершении блокировку сна можно снять командой `termux-wake-unlock` в Termux.

Для длительного прогона в PRoot используйте [фоновый скрипт сборки](.claude/skills/build-and-test/SKILL.md#detached-builds-proot-or-any-build-longer-than-a-few-minutes). Он сохраняет логи и может запустить тесты после успешной сборки. По умолчанию в PRoot этот скрипт собирает без рендерера, для игровой сборки добавьте `--render`.
