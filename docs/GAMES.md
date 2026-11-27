# Как добавить игру в bare_app

Каждая игра bare_app — отдельная программа. bare_app запускает её на каждый сеанс,
передаёт сокет и общую память, показывает её кадры в видеослое и отдаёт ей геймпад.
Игра может упасть, но приложение останется работать. Лицензия игры не
распространяется на bare_app.

Путь зависит от того, на чём написана игра:

| Игра | Что сделать | Код bare_app |
|---|---|---|
| SDL2, есть в Buildroot или собирается пакетом | пакет + `game.ini` в образе | не меняется |
| SDL2, собрана отдельно и скопирована с ПК | каталог на `/games` с `game.ini` | не меняется |
| без SDL (свой движок) | связь с bare_app в игре + запись в реестре | один файл и строка в таблице |

Первые два пути работают благодаря SDL2 SDK: он собран с драйверами `bareapp`
(опция `bare-app.SDL=y` в прошивке). Почти все открытые порты под Linux используют
SDL2, поэтому обычно хватает первого пути.

## Что получает игра

**Экран.** Режим рабочего стола SDL — размер видеослоя: 480×320 на OGA, 854×480 на GO
Ultra. Окно любого размера вписывается в экран с сохранением пропорций и чёрными
полями. Полноэкранные режимы 320×200, 320×240, 640×400, 640×480 и 800×600 тоже
принимаются и вписываются так же. Программный рендер копируется в кадр. OpenGL ES 2/3
рисует GPU вне экрана, кадр читается после каждого `SDL_GL_SwapWindow`. Настольного
OpenGL нет. Кадры идут не чаще 60 в секунду, как при vsync.

**Геймпад.** Геймпад bare_app — один `SDL_GameController` с именем «bare_app
gamepad». Раскладка по умолчанию:

| Кнопка устройства | Кнопка контроллера |
|---|---|
| крестовина | dpup, dpdown, dpleft, dpright |
| A, B, X, Y | a, b, x, y (по надписям, не по положению) |
| L1, R1 | leftshoulder, rightshoulder |
| L2, R2 | lefttrigger, righttrigger (0 или полностью) |
| Select, F2 | back |
| Start, F1 | start |
| Menu | guide |
| F3, F4 | misc1, paddle1 |
| левый стик, правый стик | leftx/lefty, rightx/righty |

F5 сворачивает игру, F6 открывает быстрое меню (там «Закрыть игру»), кнопки громкости
меняют громкость.
Эти кнопки остаются у bare_app. Для игр без поддержки контроллера кнопки можно
превратить в клавиши строкой `keys`. Тогда направления левого стика тоже нажимают
клавиши крестовины.

**Звук.** `SDL_AUDIODRIVER=alsa` и `AUDIODEV` со звуковой картой платы.

**Каталог данных.** `/data/<игра>`: это HOME игры и её рабочий каталог,
`XDG_DATA_HOME`, `XDG_CONFIG_HOME` и `XDG_CACHE_HOME` лежат внутри. Туда попадает всё,
что игра пишет через `SDL_GetPrefPath()` или в `~`. Раздел `/data` — ext4, он
переживает перезапись образа. `/games` смонтирован только для чтения.

**Язык.** `BARE_APP_LANG` (`en`, `ru`) и подстановка `{lang}` в аргументах.

**Выход.** Когда игра завершается сама с кодом 0, экран игры закрывается. С другим
кодом или по сигналу экран показывает причину (см. «Запуск, который не удался» ниже). Когда игру закрывает игрок (X на плитке, «Закрыть игру» в быстром меню), она
получает SIGTERM, который SDL превращает в `SDL_QUIT`. Если через секунду игра ещё
работает, её убивает SIGKILL. Когда сокет bare_app закрывается, игра тоже получает
`SDL_QUIT`.

Вывод игры (stdout, stderr) попадает в журнал запуска (`src/games/game_log.h`):
`/data/logs/<игра>/1.log` у последнего запуска, `2.log` и `3.log` у двух прежних
(`<игра>` — имя каталога игры, `monkey1`, или id игры со своим движком, `homm3`).
Каждая строка — с секундами от старта. В начале файла записано, что запущено (программа,
аргументы, каталог, добавленные переменные окружения, ядро). В конце — как игра
закончилась (код выхода, сигнал или «stopped by bare_app», если её закрыл игрок) и что
за это время писало ядро (`/dev/kmsg`: OOM, сбои GPU). От очень разговорчивой игры
остаются первые 128 КБ и последние 128 КБ, между ними строка `[... N bytes left out ...]`.
Хвост дописывается раз в 5 секунд, так что после зависания приставки бо́льшая часть
журнала остаётся. Каталог задаёт платформа (`platform.game_logs`; на ПК журнала нет), его
можно заменить переменной `BARE_APP_GAME_LOGS`. В `/var/log/bare_app.log` остаётся
строка `gamelog: the game's log: <путь>`.

Код выхода 0 ещё не значит, что игра не упала: Xash3D ловит SIGSEGV сам, печатает
стек (`Crash: signal 11 ...`) и выходит с кодом 0.

### Данные игры: размеры и удаление

Экран опций игры (Y на плитке, `screens/options.c`) показывает, сколько занимают
файлы игры на карте и её сохранения с настройками, и удаляет то или другое после
вопроса игроку. Где что лежит, говорит `game_def.storage` (`struct game_storage`):
`files` — каталог игры на карте (пусто для игр из образа, Doom), `data` — каталоги
сохранений и настроек. Считает и удаляет сервис файлов (`FILES_SIZE`, `FILES_DELETE`
через `ACT_FILES`, карта на время удаления открывается на запись); экран узнаёт своё
задание по номеру `ctx files.job`. Свёрнутая игра этой же игры закрывается перед
удалением.

| Игра | files | data |
|---|---|---|
| Wine | `/games/<каталог>` | дерево `writable` рядом с префиксом (`/data/wine/games/<каталог>`) и каждое `saves =` из wine.ini в профиле Windows (`drive_c/users/<пользователь>/…`) |
| game.ini | каталог ini, кроме лежащих в образе (`/usr/…`) | `/data/<имя ini>` (её `HOME`) |
| Герои III | каталог игры | `<data>/vcmi`, `<data>/config/vcmi`, `<data>/cache/vcmi` |
| Half-Life | каталог игры | каталог данных Xash3D |
| Doom | — | `CONFIG_GAME_DOOM_DIR` |

Windows-игра, которая пишет сохранения в профиль (Документы, AppData), должна назвать
эти каталоги ключом `saves` в своём wine.ini, иначе «удалить сохранения» сотрёт только
её `writable`-файлы. Путь — от профиля, через `/`, выше профиля не выходит (`..`,
абсолютные пути и диски отбрасываются).

### Запуск, который не удался

Когда игра закончилась сама (не её закрыл игрок: закрытие игроком передаётся в
`view_video_end_cb` как `quit`, и журнал тогда не читается), экран игры решает, удался ли запуск
(`src/games/game_errors.h`). Не удался, если игра вышла по сигналу или с кодом не 0,
или если её журнал подходит под правило с `crash = yes`: Wine-игры и Half-Life после
падения выходят с кодом 0 (bare_app_wine отдаёт 0 при любом коде Windows-программы,
Monkey Island и Pirates! выходят из меню с 1). Правила лежат в `data/errors.ini`
(ставится в `/usr/share/bare_app/errors.ini`, другой файл — `BARE_APP_ERRORS`). Каждое
правило — секция: `match` (кусок строки, `*` — любой текст, он же `%1` в тексте),
`require` (что ещё должно быть), `exclude` (строка с таким куском не считается: так
отсеиваются служебные программы Wine из `C:\windows\` — rundll32, winedevice, — которые
падают при первом запуске после обновления Wine, хотя игра работает), `where = kernel`
(искать в сообщениях ядра, иначе в выводе игры), `crash`, `text` и `text.ru`. Срабатывает первое подходящее, поэтому более
точные правила стоят выше. Правило без `crash` только объясняет запуск, который и так
не удался (подсказки вроде «Read-only file system»).

Экран показывает заголовок («Игра закрылась с ошибкой» / «Игра не запустилась»), текст
правила или расшифровку кода и сигнала, строку с кодом и путём к журналу. A запускает
игру снова на том же экране, X показывает конец журнала (12 КБ, крестовина листает,
X или B возвращают описание), Y сохраняет отчёт для сообщения об ошибке (`ACT_REPORT`
с именем игры: `ctl_report.c` запускает команду платформы `platform.report`, в SDK —
`/usr/sbin/bare-report`, и всплывающее сообщение говорит, куда лёг файл), B уходит на
главный экран. В `/var/log/bare_app.log` —
строка `game: the launch failed: ...` с правилом.

Правило пишется по строке, которую программа действительно печатает: её нужно найти в
исходниках (Wine 11, winebare.drv, Box64, Xash3D, ядро) или в журнале запуска, а не
придумывать. Проверка — `test_game_errors` в `tests/test_core.c` (таблица случаев на
синтетических правилах и строки настоящих программ на `data/errors.ini`) и сценарии 5–7
в `tests/game_log.cmake`.

## game.ini

Пункт меню появляется для каждого файла:

- `/games/<игра>/game.ini` — игра на карте вместе со своим описанием: так SDK ставит
  все игры с файлами на карте (`games/<игра>/overlay/game.ini` в SDK, его кладёт
  `scripts/games-image.py`), даже если движок — пакет образа (DOOM 3, RTCW, UT2004);
- `/usr/share/bare_app/games/<игра>.ini` — игра целиком в образе (пакет Buildroot,
  например Chocolate Doom с WAD из rootfs).

`<игра>` — имя файла или каталога. От него зависит каталог данных `/data/<игра>`,
поэтому его лучше не менять после первого запуска. Список каталогов задаёт
`GAME_NATIVE_DIRS` в Kconfig (`/games /usr/share/bare_app/games`); одно имя берётся из
первого каталога, где оно есть, так что описание на карте заменяет описание пакета.
Файлы читаются заново при каждом показе главного меню и когда меняются каталоги игр
(проверка раз в 2 секунды, пока открыт главный экран). Игра, у которой нет файлов
из `exe` и `needs`, в меню не показывается.

Короткий пример:

```ini
name = My Game
exe = /usr/bin/mygame
args = --fullscreen
needs = /games/mygame/data.pak
keys = a=Space, b=Left Ctrl, start=Return, f1=Escape
hint = A  jump    B  fire    F1  menu\nF5  minimise    F6  quick menu
hint.ru = A  прыжок    B  огонь    F1  меню\nF5  свернуть    F6  быстрое меню
```

Все ключи с пояснениями — в [game.ini](game.ini). Самые нужные:

| Ключ | Что задаёт |
|---|---|
| `name` | текст пункта меню |
| `exe` | программа; относительный путь — от каталога ini |
| `args` | аргументы; `"кавычки"` сохраняют пробелы |
| `needs` | файл, без которого игра не запустится; можно несколько строк. Если его нет, экран пишет «Не найдено: <путь>» |
| `keys` | кнопки как клавиши: `кнопка=имя клавиши SDL` через запятую; `lbutton`, `rbutton`, `mbutton` — кнопки мыши |
| `gamepad` | другая раскладка контроллера: `f3=guide, l2=none` |
| `scale`, `filter` | `fit`, `stretch`, `integer`; `linear`, `nearest` |
| `hint`, `hint.ru` | подсказка после первого кадра, `\n` — новая строка |
| `cover` | картинка игры на главном экране (PNG); путь относительно ini. По умолчанию `cover.png` рядом с `game.ini`, а для `<id>.ini` — `<id>.png` |
| `volume_triggers` | `yes` (или `volume = triggers`, как в `wine.ini`): L2/R2 меняют громкость и не идут в игру |
| `[env]` | любые переменные окружения игры |

Имена кнопок: `up down left right a b x y l1 r1 l2 r2 select start menu f1`…`f6`.
Имена клавиш — как у `SDL_GetScancodeFromName()`: `Return`, `Escape`, `Space`,
`Left Ctrl`, `Right Shift`, `Tab`, `Comma`, `A`…`Z`, `F1`…`F12`.

Игре, которая ждёт мышь (меню с курсором), стик можно сделать мышью: в `[env]`
`SDL_BAREAPP_MOUSE = rstick` (или `stick` — левый). Курсор едет тем быстрее, чем
сильнее отклонён стик (квадратично: у центра — точные движения), до
`SDL_BAREAPP_MOUSE_SPEED` пикселей окна в секунду (800). Оси этого стика контроллер
игры больше не получает, чтобы игра не видела его дважды. Клик — кнопка с `lbutton` в
`keys`. Так сделан UT2004: правый стик — мышь (курсор в меню, обзор в матче), A — клик.

В `args`, `dir` и `[env]` подставляются `{width}` и `{height}` (размер видеослоя),
`{lang}`, `{data}` (каталог данных) и `{dir}` (каталог ini).

## Пример: Chocolate Doom из Buildroot

Chocolate Doom уже есть в Buildroot и использует SDL2. Чтобы он появился в меню, в SDK
добавлено четыре вещи и ни одной строки кода.

**1. Описание игры** `board/common/buildroot/package/bare-app/games/chocolate-doom.ini`:

```ini
name = Chocolate Doom
exe = /usr/bin/chocolate-doom
args = -iwad /usr/share/games/doom/doom1.wad
needs = /usr/share/games/doom/doom1.wad
keys = up=Up, down=Down, left=Left, right=Right, a=Right Ctrl, b=Space, x=Right Shift, y=Return, l1=Comma, r1=Period, select=Tab, start=Escape, f1=Escape, f2=Tab, f3=Y, f4=N
hint = A  fire    B  use    X  run    Y  enter    L1/R1  strafe\nF1  menu    F2  map    F3/F4  yes/no    F5  minimise    F6  quick menu
```

Клавиши в `keys` — стандартные клавиши Doom: огонь на правом Ctrl, «использовать» на
пробеле, бег на правом Shift, шаг вбок на запятой и точке. Контроллер Chocolate Doom
по умолчанию не читает, поэтому кнопки идут как клавиши.

**2. Опция** в `board/common/buildroot/package/bare-app/Config.in`:

```kconfig
config BR2_PACKAGE_BARE_APP_CHOCOLATE_DOOM
	bool "Chocolate Doom (an SDL2 game by its game.ini)"
	depends on BR2_PACKAGE_BARE_APP_SDL
	depends on BR2_USE_MMU # chocolate-doom
	select BR2_PACKAGE_CHOCOLATE_DOOM
	select BR2_PACKAGE_SDL2_MIXER # sound and OPL music
	select BR2_PACKAGE_DOOM1_WAD
```

**3. Установка ini** — строка в `bare-app.mk`, остальное делает общий хук:

```make
BARE_APP_GAME_INIS-$(BR2_PACKAGE_BARE_APP_CHOCOLATE_DOOM) += chocolate-doom.ini
```

**4. Прошивка** — опции в конфигурации прошивки (в `configs/ogu_defconfig` Chocolate Doom
сейчас выключен: у bare_app свой Doom):

```make
APPS_CONFIG := ... bare-app.SDL=y bare-app.CHOCOLATE_DOOM=y
```

На GO Ultra игра идёт на GPU со звуком, 34–35 кадров в секунду (темп Doom — 35
тиков), процесс занимает около половины ядра.

## Пример: новая SDL2-игра, которой нет в Buildroot

Пусть игра называется `mygame`, собирается CMake и нуждается в SDL2 и SDL2_mixer.
Её данные в образ не входят: пользователь копирует их в `/games/mygame`.

**1. Пакет Buildroot** в `board/common/buildroot/package/mygame/`.

`Config.in`:

```kconfig
config BR2_PACKAGE_MYGAME
	bool "mygame"
	depends on !BR2_STATIC_LIBS # sdl2
	select BR2_PACKAGE_SDL2
	select BR2_PACKAGE_SDL2_MIXER
	help
	  My Game, an SDL2 game. The game data is not included: copy
	  it to mygame/ of the games partition (GAMES, /games).

	  https://example.org/mygame
```

`mygame.mk`:

```make
MYGAME_VERSION = 1.2.3
MYGAME_SITE = $(call github,author,mygame,v$(MYGAME_VERSION))
MYGAME_LICENSE = GPL-2.0+
MYGAME_LICENSE_FILES = LICENSE
MYGAME_DEPENDENCIES = sdl2 sdl2_mixer
MYGAME_CONF_OPTS = -DDATA_DIR=/games/mygame

$(eval $(cmake-package))
```

Строку `source "$BR2_EXTERNAL_SDK_PATH/package/mygame/Config.in"` добавить в
`board/common/buildroot/Config.in`. Хеш архива кладут в `mygame.hash`, им Buildroot
проверяет загрузку.

**2. Описание** — `games/mygame/overlay/game.ini` в SDK: его кладёт на карту вместе с
данными `scripts/games-image.py` (`overlay = games/mygame/overlay` в секции
`[mygame]` манифеста `games/games.manifest`), как у DOOM 3, RTCW и UT2004. Пакет в
образе ставит только движок: пункт меню появляется и пропадает вместе с игрой на
карте, а исправить описание (кнопки, подсказку, аргументы) можно без нового rootfs.

```ini
name = My Game
exe = /usr/bin/mygame
; относительные пути — от каталога этого файла (/games/mygame)
needs = data.pak
args = --data {dir}
hint = A  jump    B  fire    Start  menu\nF5  minimise    F6  quick menu
hint.ru = A  прыжок    B  огонь    Start  меню\nF5  свернуть    F6  быстрое меню
```

Без `data.pak` игры нет в меню. Если игра вся в образе (данные тоже ставит пакет),
описание можно положить и в образ: `$(INSTALL) -D -m 0644 ... mygame.ini
$(TARGET_DIR)/usr/share/bare_app/games/mygame.ini` в `mygame.mk`; описание с тем же
именем на карте всё равно заменит его.

Если игра понимает контроллер SDL, строка `keys` не нужна. Если игра рисует меньшим
окном и мелкие пиксели размываются, помогает `filter = nearest` или
`scale = integer`.

**3. Опция** в `board/common/buildroot/package/bare-app/Config.in` — игра включается
одной строкой `APPS_CONFIG` прошивки:

```kconfig
config BR2_PACKAGE_BARE_APP_MYGAME
	bool "My Game"
	depends on BR2_PACKAGE_BARE_APP_SDL
	select BR2_PACKAGE_MYGAME
```

(Ini чужого пакета Buildroot, как `chocolate-doom.ini`, лежит в
`package/bare-app/games/` и ставится строкой `BARE_APP_GAME_INIS-...` в `bare-app.mk`.)

**4. Прошивка и сборка:**

```make
APPS_CONFIG += bare-app.MYGAME=y      # configs/ogu_defconfig
```

```sh
make rootfs        # пакет, bare_app
make               # или весь образ
scripts/games-image.py --card /media/$USER/GAMES --games mygame   # данные и game.ini на карту
```

Пересобирать образ для проверки не обязательно. Достаточно скопировать на плату
программу, а на карту — `game.ini`; главное меню само заметит новую игру (каталоги
игр проверяются раз в 2 секунды):

```sh
T=output/ogu/buildroot/target
tar -C $T -cf - usr/bin/mygame | ssh root@192.168.7.2 'tar -C / -xf -'
tar -C games/mygame/overlay -cf - . | ssh root@192.168.7.2 \
    'mount -o remount,rw /games && tar -C /games/mygame -xf - && mount -o remount,ro /games'
```

## Пример: игра, скопированная на /games

Готовую программу можно положить на раздел игр без пакета, например через экран
«USB-диск». Программа должна быть собрана под aarch64 тулчейном SDK
(`make rootfs-sdk` или `output/<прошивка>/buildroot/host/bin/aarch64-buildroot-linux-gnu-gcc`)
и использовать библиотеки образа.

```text
/games/mygame/
    game.ini
    mygame          программа
    data/           её файлы
```

```ini
name = My Game
exe = mygame
dir = {dir}
needs = data
```

`exe` и `needs` здесь относительные: они считаются от каталога ini. `dir = {dir}`
делает рабочим каталогом сам каталог игры, если игра ищет данные рядом с собой.
Писать туда она не сможет: `/games` только для чтения. Сохранения и настройки должны
идти в HOME, то есть в `/data/mygame`.

## Пример: игра со своим движком без SDL

Если в движке нет SDL или его вывод нужно делать по-своему (лупа в Героях III, рендер
Half-Life), игра говорит с bare_app напрямую, а в bare_app добавляется запись реестра.

**Сторона игры.** Протокол — `src/games/game_ipc.h`: игра получает дескриптор 3
(сокет `SOCK_SEQPACKET`) и 4 (memfd с тремя кадрами XRGB8888). Сторона игры уже
написана в `src/games/game_ipc_client.h` (только заголовок, C и C++). Оба заголовка под
лицензией MIT, их можно включать в игру с любой лицензией. В Buildroot они лежат в
`$(STAGING_DIR)/usr/include/bare_app/` (`games/`, `core/`), пакет игры зависит от
`bare-app`. Минимальный цикл:

```c
#include <poll.h>

#include "core/input.h"             /* enum gp_button, enum gp_axis */
#include "games/game_ipc_client.h"

struct game_link app;
struct game_msg m;
int n;

if (game_link_open(&app, false) < 0)
	exit(2);                    /* запущена не из bare_app */
for (;;) {
	/* кнопки и оси; ждать их можно poll() на GAME_IPC_SOCK */
	while ((n = game_link_recv(&m)) > 0) {
		if (m.type == GAME_MSG_BUTTON)
			on_button(m.code, m.pressed, m.flags & GAME_BTN_STICK);
		else if (m.type == GAME_MSG_AXIS)
			on_axis(m.code, m.value);   /* -32767..32767 */
	}
	if (n < 0)
		break;              /* bare_app закрыл сокет: выйти */

	/* кадр app.shm->width x app.shm->height, строка app.shm->stride байт */
	draw(game_link_frame(&app));
	if (game_link_publish(&app) < 0)
		break;
}
```

Кадр уже должен быть размера слоя: масштабирует игра. Неизменившиеся кадры лучше не
отправлять. Готовые образцы: `tests/fake_game.c` (самый короткий),
`ports/doom/doom_main.c`, `ports/wine/bare_app_wine.c`.

**Сторона bare_app.** Файл `src/games/mygame.c`:

```c
/*
 * My Game (GAME_MYGAME): mygame with its bare_app link (SDK package mygame).
 */
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "core/log.h"
#include "game.h"

#define TAG "mygame"

static const char *mygame_missing(int entry)
{
	(void)entry;
	if (access(CONFIG_GAME_MYGAME_PROGRAM, X_OK) < 0)
		return CONFIG_GAME_MYGAME_PROGRAM;
	if (access("/games/mygame/data.pak", R_OK) < 0)
		return "/games/mygame/data.pak";
	return NULL;
}

static struct game_proc *mygame_start(int entry, const struct game_env *ge)
{
	char data[PATH_MAX];
	char *const argv[] = { (char *)"mygame", (char *)"--lang", (char *)ge->lang, NULL };
	const char *missing = mygame_missing(entry);
	struct game_vars env = { 0 };

	if (missing) {
		LOGE(TAG, "%s: %s", missing, strerror(ENOENT));
		errno = ENOENT;
		return NULL;
	}
	/* BARE_APP_MYGAME_DATA подменяет каталог при проверке на ПК */
	if (game_proc_mkdir(game_setting("BARE_APP_MYGAME_DATA", "/data/mygame"),
			    data, sizeof(data)) < 0)
		return NULL;
	/* окружение поверх окружения bare_app; для SDL-игры звук — game_vars_sdl_audio() */
	game_vars_add(&env, "MYGAME_DATA=%s", data);
	game_vars_add(&env, "MYGAME_PCM=%s", ge->pcm ? ge->pcm : "");
	struct game_spawn s = { .path = CONFIG_GAME_MYGAME_PROGRAM, .argv = argv, .env = env.v,
				.dir = data, .width = ge->width, .height = ge->height };

	return game_proc_start(&s);
}

const struct game_def game_mygame = {
	.id = "mygame",
	.title = S_MYGAME,
	.hint = S_MYGAME_HINT,
	.trigger_volume = true,		/* L2/R2 — громкость */
	.missing = mygame_missing,
	.start = mygame_start,
};
```

Остальное — по строке в нескольких местах:

- `src/games/games.c`: `extern const struct game_def game_mygame;` и строка
  `&game_mygame,` под `#ifdef CONFIG_GAME_MYGAME` там, где игра должна стоять в меню;
- `Kconfig`, меню «Games»:

  ```kconfig
  config GAME_MYGAME
  	bool "My Game (separate program)"
  	depends on VIEW_LVGL
  	select GAMES

  config GAME_MYGAME_PROGRAM
  	string "Program"
  	depends on GAME_MYGAME
  	default "/usr/bin/mygame"
  ```

- `CMakeLists.txt`: `add_if(CONFIG_GAME_MYGAME src/games/mygame.c)`;
- `src/gui/view/core/i18n.h` и `i18n.c`: `S_MYGAME`, `S_MYGAME_HINT` на английском и
  русском;
- `configs/ogu_defconfig` и `oga_defconfig`: `CONFIG_GAME_MYGAME=y` для сборки без
  Buildroot (`tools/oga.sh`). В образе игру включает опция пакета bare-app: строка
  `CONFIG_GAME_MYGAME=$(call BARE_APP_YN,$(BR2_PACKAGE_BARE_APP_MYGAME))` в
  `BARE_APP_KCONFIG` в `bare-app.mk`, тогда она включается в одном месте,
  `APPS_CONFIG` прошивки;
- если игре нужно знать что-то о плате, это строка `"mygame.ключ=значение"` в
  `game_opts` платформы (`src/platforms/*.c`), игра читает её `platform_opt()`, как
  Герои читают `homm3.view`.

Поля `struct game_def`, которые здесь не понадобились:

| Поле | Когда нужно |
|---|---|
| `missing_fmt` | своё сообщение вместо «Не найдено: %s» (Doom: «Нет IWAD-файла») |
| `entries`, `info` | у игры несколько пунктов, найденных во время работы (Windows-игры, игры из ini) |
| `hint_for`, `minimize_for` | подсказка и кнопка сворачивания зависят от платы (Герои на GO Ultra сворачиваются F1) |

Экран, меню, сворачивание, диалог закрытия и сообщения об ошибках bare_app делает
сам, по таблице. Подробнее об устройстве — раздел «Игры в отдельном процессе» в
[ARCHITECTURE.md](ARCHITECTURE.md).

## Проверка на ПК

Как устроена связь, проверяет `ctest` в `build-host`: тест `game_smoke` запускает
`tests/fake_game.c` по его `game.ini` из меню, нажимает кнопки, сворачивает игру,
возвращает её и проверяет оба выхода. Свою игру можно погонять так же.

Без платы игру можно проверить в симуляторе. Нужен SDL2 2.32 с патчем SDK:

```sh
tar xzf dl/sdl2/SDL2-2.32.10.tar.gz && cd SDL2-2.32.10
patch -p1 < board/common/buildroot/package/bare-app/sdl2/0001-*.patch
cp apps/bare_app/src/games/game_ipc.h apps/bare_app/src/games/game_ipc_client.h \
   apps/bare_app/src/core/input.h src/video/bareapp/
mkdir build && cd build && ../configure --prefix=$HOME/sdl-bareapp --enable-bareapp
make -j8 && make install
```

Игру собрать с этой библиотекой или указать её в `[env]`:
`LD_LIBRARY_PATH = /home/me/sdl-bareapp/lib`. Видеослой есть только у платформы
`pc-mem`, кнопки подаются строкой на stdin, снимок пишется при выходе:

```sh
echo "wait:800 down down down a wait:3000 a b" | \
    BARE_APP_NATIVE_DIRS=$PWD/my-games BARE_APP_NATIVE_DATA=/tmp/games-data \
    BARE_APP_SHOT=/tmp/shot.ppm timeout 8 build-host/bare_app -p pc-mem
tools/ppm2png.py /tmp/shot.ppm /tmp/shot.png
```

## Если что-то не так

| Признак | Где смотреть |
|---|---|
| игры нет в меню | ini лежит не там или в нём нет `exe`; в журнале `native: ...: no exe` |
| «Не найдено: <путь>» | `exe` не исполняемый или нет файла из `needs` |
| игра стартует и сразу закрывается с ошибкой | её вывод в `/data/logs/<игра>/1.log` |
| чёрный экран, «Загрузка...» не проходит | игра выбрала другой видеодрайвер: в `[env]` не должно быть `SDL_VIDEODRIVER`; подробности драйвера — `SDL_LOGGING = video=debug` в `[env]` |
| игра не видит контроллер | она читает `/dev/input` сама, а не через SDL, или знает только клавиатуру: тогда помогает `keys` |
| медленно на OGA | рендер GPU читается медленнее, чем рисует процессор: `SDL_RENDER_DRIVER = software` в `[env]` |
| изменения патча SDL2 не попали в образ | Buildroot сам SDL2 не пересобирает: `make rootfs-make BR=sdl2-dirclean`, затем `make rootfs` |
