#include "i18n.h"

#include <string.h>

#ifdef CONFIG_LANG_RU
#define RU(s) , s
enum { LANG_EN, LANG_RU, LANG_COUNT };
static const char *const names[LANG_COUNT] = { "en", "ru" };
#else
#define RU(s)
enum { LANG_EN, LANG_COUNT };
static const char *const names[LANG_COUNT] = { "en" };
#endif

static const char *const strings[S_COUNT][LANG_COUNT] = {
	[S_INPUT_TEST]      = { "Input test" RU("Тест ввода") },
	[S_SETTINGS]        = { "Settings" RU("Настройки") },
	[S_LAYERS]          = { "Layers" RU("Слои") },
	[S_QUIT]            = { "Quit" RU("Выход") },
	[S_BENCH]           = { "Stress test" RU("Стресс-тест") },
	[S_BRIGHTNESS]      = { "Brightness" RU("Яркость") },
	[S_NOT_AVAILABLE]   = { "not available" RU("недоступна") },
	[S_STICK_CAL_REST]  = { "Let go of the sticks...\nB  cancel"
				RU("Отпустите стики...\nB  отмена") },
	[S_STICK_CAL_TURN]  = { "Turn the sticks along their edge, slowly, 2-3 times\n"
				"A  save    Y  reset    B  cancel"
				RU("Медленно обведите стиками край, 2-3 круга\n"
				   "A  сохранить    Y  сброс    B  отмена") },
	[S_STICK_CAL_SAVED] = { "Sticks calibrated" RU("Стики откалиброваны") },
	[S_STICK_CAL_RESET] = { "Calibration reset" RU("Калибровка сброшена") },
	[S_STICK_CAL_NOT_SAVED] = { "Could not save the calibration"
				    RU("Не удалось сохранить калибровку") },
	[S_LAYERS_VIDEO]    = { "Video layer: test pattern (hardware plane)\n"
				"UI layer: LVGL with alpha on top\n"
				"B  back"
				RU("Видеослой: тестовая таблица (аппаратная плоскость)\n"
				   "Интерфейс: LVGL с прозрачностью поверх\n"
				   "B  назад") },
	[S_LAYERS_NO_VIDEO] = { "This display has no video layer\n"
				"(fbdev, SDL or memory display)\n"
				"B  back"
				RU("У этого экрана нет видеослоя\n"
				   "(fbdev, SDL или экран в памяти)\n"
				   "B  назад") },
	[S_BATTERY_LOW_FMT] = { "Battery low: %d%%" RU("Батарея разряжена: %d%%") },
	[S_CHARGER_CONNECTED]    = { "Charger connected" RU("Зарядка подключена") },
	[S_CHARGER_DISCONNECTED] = { "Charger disconnected" RU("Зарядка отключена") },
	[S_LANGUAGE]        = { "Language" RU("Язык") },
	[S_LANG_NAME]       = { "English" RU("Русский") },
	[S_DOOM]            = { "Doom" },
	[S_DOOM_NO_WAD_FMT] = { "No Doom IWAD file:\n%s" RU("Нет IWAD-файла Doom:\n%s") },
	[S_HOMM3]           = { "Heroes III" RU("Герои III") },
	[S_HALFLIFE]        = { "Half-Life" },
	[S_GAME_LOADING]    = { "Loading..." RU("Загрузка...") },
	[S_GAME_MISSING_FMT] = { "A file the game needs is not there:\n%s\n\nCheck that the game was copied "
				 "onto the games card whole."
				 RU("Нет файла, нужного игре:\n%s\n\nПроверьте, что игра целиком скопирована "
				    "на карту игр.") },
	[S_GAME_FAILED]     = { "The game did not start: bare_app's log (/var/log/bare_app.log) says why."
				RU("Игра не запустилась. Причина записана в журнале bare_app "
				   "(/var/log/bare_app.log).") },
	[S_GAME_EXIT_FMT]   = { "The game stopped with an error (status %d), see the log\nB  back"
				RU("Игра завершилась с ошибкой (код %d), подробности в логе\nB  назад") },
	[S_GAME_SIGNAL_FMT] = { "The game crashed (signal %d)\nB  back"
				RU("Игра упала (сигнал %d)\nB  назад") },
	[S_GAME_ERROR]      = { "The game ended with an error" RU("Игра закрылась с ошибкой") },
	[S_GAME_NOT_STARTED] = { "The game did not start" RU("Игра не запустилась") },
	[S_GAME_ERR_CRASH_FMT] = { "The game crashed (signal %d)." RU("Игра упала (сигнал %d).") },
	[S_GAME_ERR_KILLED] = { "The game was stopped from outside (signal 9): the system does so when "
				"memory runs out, for one."
				RU("Игру принудительно остановили (сигнал 9). Так система поступает, "
				   "например, когда не хватает памяти.") },
	[S_GAME_ERR_EXIT_FMT] = { "The game ended with error code %d."
				  RU("Игра закрылась с кодом ошибки %d.") },
	[S_GAME_ERR_PROGRAM] = { "The game's program could not be started."
				 RU("Программу игры не удалось запустить.") },
	[S_GAME_ERR_MORE]   = { "Its launch log (X) tells more." RU("Подробности есть в журнале запуска (X).") },
	[S_GAME_EXPLAIN]    = { "Explanation" RU("Описание") },
	[S_GAME_ERR_ADVICE] = { "Start it again. If it happens again, its launch log (X) tells more."
				RU("Попробуйте запустить её ещё раз. Если ошибка повторится, подробности "
				   "есть в журнале запуска (X).") },
	[S_GAME_ERR_SIGNAL_FMT] = { "signal %d" RU("сигнал %d") },
	[S_GAME_ERR_STATUS_FMT] = { "exit status %d" RU("код выхода %d") },
	[S_GAME_LOG_AT_FMT] = { "Log: %s" RU("Журнал: %s") },
	[S_GAME_RETRY]      = { "Start again" RU("Запустить снова") },
	[S_GAME_HEAL_RETRY] = { "Fix and start again" RU("Исправить и запустить снова") },
	[S_GAME_HEALING]    = { "Fixing..." RU("Исправляю...") },
	[S_GAME_HEALED]     = { "Fixed: the game starts again" RU("Исправлено, игра запускается снова") },
	[S_GAME_HEAL_DLL_FMT] = { "The device can fix it: A puts %s from the card's redist folder (DirectX "
				  "files included) into the game's folder and starts the game again."
				  RU("Приставка может исправить это сама: A положит %s из папки redist на карте (в "
				     "том числе из файлов DirectX) в папку игры и запустит игру снова.") },
	[S_GAME_HEAL_WRITABLE_FMT] = { "The device can fix it: A lets the game write %s (its own copy "
				       "next to its settings) and starts it again."
				       RU("Приставка может исправить это сама: A разрешит игре запись в %s "
					  "(своя копия рядом с настройками) и запустит её снова.") },
	[S_GAME_HEAL_NEED_FMT] = { "%s is not in the games card's redist folder: put it (32-bit) there and try again"
				   RU("%s нет в папке redist на карте игр: положите её (32-битную) туда и повторите") },
	[S_GAME_HEAL_EXISTS_FMT] = { "%s is in the game's folder already: the reason is another one."
				     RU("%s уже есть в папке игры: дело в другом.") },
	[S_GAME_HEAL_BUSY_FMT] = { "A game is being installed: try %s again when it is done."
				   RU("Идёт установка игры: исправьте %s, когда она закончится.") },
	[S_GAME_HEAL_FAILED_FMT] = { "Could not fix %s: save a report." RU("Не вышло исправить %s: сохраните отчёт.") },
	[S_GAME_LOG]        = { "Log" RU("Журнал") },
	[S_REPORT]          = { "Report" RU("Отчёт") },
	[S_REPORT_SAVE]     = { "Save a report" RU("Сохранить отчёт") },
	[S_REPORT_SAVING]   = { "Saving the report..." RU("Сохраняю отчёт...") },
	[S_REPORT_SAVED]    = { "Report saved on the games card:" RU("Отчёт сохранён на карте игр:") },
	[S_REPORT_SAVED_DATA] = { "Report saved in the device's memory:" RU("Отчёт сохранён в памяти приставки:") },
	[S_GAME_ERR_REPORT] = { "To tell of the error, save a report (Y) and send it."
				RU("Чтобы сообщить об ошибке, сохраните отчёт (Y) и отправьте его.") },
	[S_OPT_DATA]        = { "The game's data" RU("Данные игры") },
	[S_OPT_FILES]       = { "The game on the card" RU("Игра на карте") },
	[S_OPT_SAVES]       = { "Saved games and settings" RU("Сохранения и настройки") },
	[S_OPT_COUNTING]    = { "counting..." RU("считаю...") },
	[S_OPT_NONE]        = { "none" RU("нет") },
	[S_OPT_DEL_DATA]    = { "Delete saved games and settings" RU("Удалить сохранения и настройки") },
	[S_OPT_DEL_GAME]    = { "Delete the game" RU("Удалить игру") },
	[S_OPT_DEL_GAME_ASK_FMT] = { "Delete \"%s\" from the games card (%s)? Its saved games stay in the "
				     "device's memory: they come back if the game is put on the card again."
				     RU("Удалить игру «%s» с карты игр (%s)? Сохранения останутся в памяти "
					"приставки и вернутся, если поставить игру снова.") },
	[S_OPT_FREES]       = { "It frees" RU("Освободится") },
	[S_OPT_DEL_DATA_ASK_FMT] = { "Delete the saved games and settings of \"%s\"? The game starts "
				     "afresh, as at its first start. Deleted:"
				     RU("Удалить сохранения и настройки игры «%s»? Игра начнётся заново, как "
					"при первом запуске. Будут удалены:") },
	[S_OPT_CLOSES_GAME] = { "The game, minimised now, is closed." RU("Свёрнутая игра будет закрыта.") },
	[S_OPT_DELETING]    = { "deleting..." RU("удаляю...") },
	[S_OPT_GAME_DELETED_FMT] = { "\"%s\" deleted" RU("Игра «%s» удалена") },
	[S_OPT_DATA_DELETED] = { "Saved games and settings deleted" RU("Сохранения и настройки удалены") },
	[S_OPT_DELETE_FAILED] = { "Could not delete all of it" RU("Не всё удалось удалить") },
	[S_OPT_DEL_BUSY]    = { "An installation or a deletion on the site runs: delete the game once it has ended"
				RU("Идёт установка или удаление с сайта: удалите игру, когда это закончится") },
	[S_OPT_RESTORE]     = { "Restore saved games" RU("Восстановить сохранения") },
	[S_OPT_LISTING]     = { "looking for copies..." RU("ищу копии...") },
	[S_OPT_NO_COPIES]   = { "no copies" RU("копий нет") },
	[S_OPT_COPY_CARD]   = { "card" RU("карта") },
	[S_OPT_COPY_MEMORY] = { "memory" RU("память") },
	[S_OPT_COPY_AUTO]   = { "auto" RU("авто") },
	[S_OPT_RESTORE_ASK_FMT] = { "Restore the saved games and settings of \"%s\" from the copy of %s? "
				    "Those there now are replaced."
				    RU("Восстановить сохранения и настройки игры «%s» из копии от %s? "
				       "Нынешние будут заменены.") },
	[S_OPT_RESTORING]   = { "restoring..." RU("восстанавливаю...") },
	[S_OPT_RESTORED]    = { "Saved games restored" RU("Сохранения восстановлены") },
	[S_OPT_RESTORE_FAILED] = { "Could not restore" RU("Не удалось восстановить") },
	[S_OPT_LIST_FAILED] = { "Could not list the copies" RU("Не удалось получить список копий") },
	[S_OPT_LIST_FAILED_FMT] = { "Could not list the copies: %s" RU("Не удалось получить список копий: %s") },
	[S_OPT_BUSY_RESTORE_FMT] = { "The saved games of \"%s\" are being restored: this game's copies come after that."
				     RU("Идёт восстановление сохранений игры «%s»: копии этой игры покажутся после него.") },
	[S_OPT_BUSY_LIST_FMT] = { "The copies of \"%s\" are being looked for: this game's come after that."
				  RU("Идёт поиск копий игры «%s»: копии этой игры покажутся после него.") },
	[S_OPT_WAIT]        = { "waiting..." RU("жду...") },
	[S_OPT_PICK]        = { "Choose" RU("Выбрать") },
	[S_OPT_LAYER_RESET] = { "Reset the Workshop's changes" RU("Сбросить правки Мастерской") },
	[S_OPT_LAYER_ASK_FMT] = { "Reset the Workshop's changes of \"%s\"? Their folder %s is deleted: "
				  "the game runs by its own recipe again."
				  RU("Сбросить правки Мастерской для игры «%s»? Папка %s будет удалена: "
				     "игра снова пойдёт по своему рецепту.") },
	[S_OPT_RESET]       = { "Reset" RU("Сбросить") },
	[S_OPT_LAYER_DONE]  = { "The Workshop's changes reset" RU("Правки Мастерской сброшены") },
	[S_AUTOBACKUP]      = { "Automatic copies of saves" RU("Автокопия сохранений") },
	[S_WEB]             = { "The device in a browser" RU("Приставка в браузере") },
	[S_WEB_CABLE]       = { "USB cable" RU("По кабелю USB") },
	[S_WEB_WIFI]        = { "Wi-Fi" RU("По Wi-Fi") },
	[S_WEB_NOT_CONNECTED] = { "not connected" RU("не подключено") },
	[S_WEB_PIN_NOTE]    = { "PIN for Wi-Fi" RU("PIN для Wi-Fi") },
	[S_WEB_NEW_PIN]     = { "New PIN" RU("Новый PIN") },
	[S_WEB_PIN_MADE]    = { "A new PIN: browsers over Wi-Fi ask for it again"
				RU("Новый PIN: браузеры по Wi-Fi спросят его заново") },
	[S_WEB_PIN_FAILED]  = { "The PIN could not be written" RU("Не удалось записать PIN") },
	[S_WEB_MODE]        = { "The device's site" RU("Сайт приставки") },
	[S_WEB_MODE_ALWAYS] = { "Always" RU("Всегда") },
	[S_WEB_MODE_AUTO]   = { "Automatic" RU("Автоматически") },
	[S_WEB_MODE_OFF]    = { "Off" RU("Выключен") },
	[S_WEB_SERVER]      = { "Server" RU("Сервер") },
	[S_WEB_RUNNING]     = { "running" RU("работает") },
	[S_WEB_OFF_SET]     = { "off in the settings" RU("выключен в настройках") },
	[S_WEB_WAITING]     = { "waiting for a connection" RU("ждёт подключения") },
	[S_WEB_STARTING]    = { "starting" RU("запускается") },
	[S_UPDATE]          = { "System update" RU("Обновление системы") },
	[S_UPD_INSTALLED]   = { "Installed" RU("Установлена") },
	[S_UPD_PREVIOUS]    = { "Spare" RU("Запасная") },
	[S_UPD_LAST_FAILED] = { "The last update did not start" RU("Последнее обновление не запустилось") },
	[S_UPD_FILES]       = { "Updates found" RU("Найденные обновления") },
	[S_UPD_NONE]        = { "None. Put an update file (.upd) into the updates folder of the games card "
				"(USB disk), then open this screen again."
				RU("Нет. Положите файл обновления (.upd) в папку updates на карте игр "
				   "(через «USB-диск») и откройте этот экран снова.") },
	[S_UPD_INSTALL_FMT] = { "Install %s" RU("Установить %s") },
	[S_UPD_INSTALL]     = { "Install" RU("Установить") },
	[S_UPD_ON_CARD]     = { "card" RU("карта") },
	[S_UPD_IN_MEMORY]   = { "memory" RU("память") },
	[S_UPD_ASK_FMT]     = { "Install the update (%s)? The system now stays as it is: if the new one does not "
				"start, the device goes back to it by itself. Games and saved games are not touched."
				RU("Установить обновление (%s)? Нынешняя система останется: если новая не "
				   "запустится, приставка сама вернётся к ней. Игры и сохранения не затрагиваются.") },
	[S_UPD_ROLLBACK]    = { "Switch to the spare system" RU("Перейти на запасную систему") },
	[S_UPD_ROLLBACK_ASK_FMT] = { "Restart the device with the spare system (%s)? The one now becomes the "
				     "spare: you can switch back the same way."
				     RU("Перезагрузить приставку с запасной системой (%s)? Нынешняя станет "
					"запасной, к ней можно вернуться так же.") },
	[S_UPD_RESTART]     = { "Restart now" RU("Перезагрузить сейчас") },
	[S_UPD_RUNNING_FMT] = { "Installing the update, step %d of %d: %s" RU("Устанавливаю обновление, шаг %d из %d: %s") },
	[S_UPD_DONE_FMT]    = { "The update (%s) is installed. It starts at the next start of the device."
				RU("Обновление (%s) установлено. Оно заработает после перезагрузки.") },
	[S_UPD_BUILD_FMT]   = { "build %s, %s" RU("сборка %s, %s") },
	[S_UPD_INSTALL_BUILD_FMT] = { "Install build %s" RU("Установить сборку %s") },
	[S_UPD_OLDER]       = { "Older than the installed one" RU("Старее установленной") },
	[S_UPD_FILES_OLDER] = { "Updates found, older than the installed one"
				RU("Найденные обновления, старее установленной") },
	[S_UPD_NO_BUILD]    = { "Without a build number" RU("Без номера сборки") },
	[S_UPD_FAILED_FMT]  = { "The update could not be installed: %s" RU("Не удалось установить обновление: %s") },
	[S_UPD_STEP_CHECK]  = { "checking the file" RU("проверка файла") },
	[S_UPD_STEP_VERIFY] = { "checking its contents" RU("проверка целостности") },
	[S_UPD_STEP_FORMAT] = { "preparing the place" RU("подготовка раздела") },
	[S_UPD_STEP_UNPACK] = { "unpacking the system" RU("распаковка системы") },
	[S_UPD_STEP_KEEP]   = { "carrying the settings over" RU("перенос настроек") },
	[S_UPD_STEP_BOOT]   = { "the last steps" RU("последние шаги") },
	[S_INSTALL_GAMES]   = { "Install games" RU("Установка игр") },
	[S_INST_FOUND]      = { "In the install folder" RU("В папке install") },
	[S_INST_EMPTY]      = { "The install folder of the games card is empty, or there is none."
				RU("Папка install на карте игр пуста или её нет.") },
	[S_INST_RESCAN]     = { "Look again" RU("Обновить") },
	[S_INST_NEW]        = { "install" RU("установить") },
	[S_INST_THERE]      = { "installed" RU("уже есть") },
	[S_INST_UNKNOWN]    = { "unknown" RU("неизвестная") },
	[S_INST_INSTALLER_SHORT] = { "not supported" RU("не поддерживается") },
	[S_INST_INSTALLER]  = { "The device cannot unpack this installer (only GOG's and other Inno Setup ones): "
				"install the game on a computer and copy its folder."
				RU("Такой установщик приставка распаковать не умеет (умеет установщики GOG и "
				   "другие Inno Setup): установите игру на компьютере и скопируйте её папку.") },
	[S_INST_NO_PROGRAM] = { "No Windows program (.exe) in this folder" RU("В этой папке нет программы Windows (.exe)") },
	[S_INST_ASK_FMT]    = { "Install \"%s\"? Its folder is moved from install into the games, with the "
				"device's settings for it."
				RU("Установить «%s»? Папка игры переедет из install к остальным играм, "
				   "с настройками для приставки.") },
	[S_INST_REPLACE_FMT] = { "\"%s\" is on the card already. Install it again? Its folder on the card is "
				 "replaced by the new one; its saved games stay."
				 RU("«%s» уже есть на карте. Установить заново? Её папка на карте будет заменена "
				    "новой, сохранения останутся.") },
	[S_INST_UNKNOWN_ASK_FMT] = { "The device has no settings for \"%s\": it is installed as a Windows game "
				     "that starts %s. It may not work, or need its controls set."
				     RU("Для игры «%s» у приставки нет готовых настроек. Она будет установлена как "
					"Windows-игра, запускающая %s. Она может не заработать или потребовать "
					"настройки управления.") },
	[S_INST_PICK_FMT]   = { "The program that starts \"%s\":" RU("Программа, которая запускает «%s»:") },
	[S_INST_RUNNING_FMT] = { "Installing \"%s\", step %d of %d: %s" RU("Устанавливаю «%s», шаг %d из %d: %s") },
	[S_INST_RUNNING_NOTE] = { "Do not turn the device off until it is done." RU("Не выключайте приставку, пока установка не закончится.") },
	[S_INST_DONE_FMT]   = { "The game \"%s\" is installed and is on the home screen now."
				RU("Игра «%s» установлена и появилась на главном экране.") },
	[S_INST_SKIPPED_FMT] = { "Files missing: %s. The game may not start without them: the user guide's "
				 "\"Installing games\" says where to get them."
				 RU("Не хватает файлов: %s. Без них игра может не запуститься: где их взять, "
				    "сказано в руководстве, глава «Установка игр».") },
	[S_INST_NEEDS_SHORT] = { "files needed" RU("нужны файлы") },
	[S_INST_NEEDS_FMT]  = { "\n\nFiles missing: %s. Without them the game may not start: put them into the "
				"redist folder of the games card and press Y to look again."
				RU("\n\nНе хватает файлов: %s. Без них игра может не запуститься. Положите их в "
				   "папку redist на карте игр и нажмите Y, чтобы проверить снова.") },
	[S_INST_PREPARE_FAILED] = { "Its preparation for the device did not finish: the game may not work as it "
				    "should."
				    RU("Подготовка игры для приставки прошла не до конца: игра может работать не "
				       "так, как задумано.") },
	[S_INST_FAILED_FMT] = { "The game could not be installed: %s" RU("Не удалось установить игру: %s") },
	/* S_INST_ERR_* and S_INST_STEP_*: bare-web of the SDK has a copy of
	 * their Russian words (ctl_install.c's fail_line()) */
	[S_INST_ERR_GONE]   = { "its folder or its program is not in the install folder any more."
				RU("её папки или программы больше нет в папке install.") },
	[S_INST_ERR_UNKNOWN] = { "the device does not know this game: choose its program."
				 RU("приставка не знает эту игру, выберите её программу.") },
	[S_INST_ERR_EXISTS_FMT] = { "the card has the folder %s already (another game, or an old copy of this one)."
				    RU("на карте уже есть папка %s (другая игра или старая копия этой).") },
	[S_INST_ERR_ROOM_FMT] = { "the games card has not enough room: the game needs %s MB."
				  RU("на карте игр не хватает места, игре нужно %s МБ.") },
	[S_INST_ERR_SETUP]  = { "the installer could not be unpacked: it is damaged, or not all of its .bin files "
				"were copied."
				RU("установщик не удалось распаковать: он повреждён или скопированы не все его "
				   "файлы .bin.") },
	[S_INST_SETUP_ASK_FMT] = { "Install \"%s\" from its installer? The device unpacks it on the card (%d MB of "
				   "free room needed) and sets the game up. Then the installer's files are deleted "
				   "from the card (the computer keeps its copy)."
				   RU("Установить «%s» из установщика? Приставка распакует его на карту (нужно %d МБ "
				      "свободного места) и настроит игру. Потом файлы установщика удалятся с карты, "
				      "на компьютере они останутся.") },
	[S_INST_SETUP_NOTE_FMT] = { "\n\nThe installer is unpacked on the card (%d MB of free room needed), its "
				    "files deleted afterwards."
				    RU("\n\nУстановщик распакуется на карту (нужно %d МБ свободного места), потом "
				       "его файлы удалятся с карты.") },
	[S_INST_RUNNING_PCT_FMT] = { "Installing \"%s\", step %d of %d: %s, %d %%"
				     RU("Устанавливаю «%s», шаг %d из %d: %s, %d %%") },
	[S_INST_REMOVE_ASK_FMT] = { "Delete \"%s\" from the install folder of the games card? Installed games are "
				    "not touched."
				    RU("Удалить «%s» из папки install на карте игр? Установленные игры это не "
				       "затронет.") },
	[S_INST_REMOVING_FMT] = { "Deleting \"%s\"..." RU("Удаляю «%s»...") },
	[S_INST_REMOVED_FMT] = { "\"%s\" is deleted from the install folder." RU("«%s» удалено из папки install.") },
	[S_INST_REMOVE_FAILED_FMT] = { "Could not delete it: %s" RU("Не удалось удалить: %s") },
	[S_INST_STEP_UNPACK] = { "unpacking the installer" RU("распаковка установщика") },
	[S_INST_ERR_CARD]   = { "the games card cannot be written. It may be damaged: check it on a computer."
				RU("на карту игр не удаётся записать. Возможно, она повреждена: проверьте её на компьютере.") },
	[S_INST_ERR_BUSY]   = { "another game is being installed or removed (on the device's screen or in a "
				"browser): wait until it is done."
				RU("сейчас уже идёт установка или удаление другой игры (на экране приставки или в "
				   "браузере), дождитесь её окончания.") },
	[S_INST_STEP_FIND]  = { "finding the game" RU("поиск игры") },
	[S_INST_STEP_FILES] = { "moving its files" RU("перенос файлов") },
	[S_INST_STEP_EXTRAS] = { "the device's settings" RU("настройки для приставки") },
	[S_INST_STEP_COVER] = { "its cover" RU("обложка") },
	[S_INST_STEP_PREPARE] = { "preparing the game" RU("подготовка игры") },
	[S_INST_STEP_DATA]  = { "its files in the memory" RU("файлы в памяти приставки") },
	[S_INST_STEP_FINISH] = { "the last steps" RU("последние шаги") },
	[S_UNIT_B]          = { "B" RU("Б") },
	[S_UNIT_KB]         = { "KB" RU("КБ") },
	[S_UNIT_MB]         = { "MB" RU("МБ") },
	[S_UNIT_GB]         = { "GB" RU("ГБ") },
	[S_UNIT_TB]         = { "TB" RU("ТБ") },
	[S_REPORT_FAILED]   = { "The report could not be saved" RU("Не удалось сохранить отчёт") },
	[S_GAME_LOG_NONE]   = { "The log could not be read." RU("Журнал прочитать не удалось.") },
	[S_VOLUME]          = { "Volume" RU("Громкость") },
	[S_OUTPUT]          = { "Output" RU("Вывод звука") },
	[S_OUT_AUTO]        = { "Auto" RU("Авто") },
	[S_OUT_SPEAKER]     = { "Speaker" RU("Динамик") },
	[S_OUT_HEADPHONES]  = { "Headphones" RU("Наушники") },
	[S_OUT_AUTO_NOW_FMT] = { "Auto: %s" RU("Авто: %s") },
	[S_NOW_SPEAKER]     = { "speaker" RU("динамик") },
	[S_NOW_HEADPHONES]  = { "headphones" RU("наушники") },
	[S_WIFI]            = { "Wi-Fi" },
	[S_NO_NETWORKS]     = { "No networks found" RU("Сети не найдены") },
	[S_WIFI_FORGET_AGAIN_FMT] = { "X again: forget %s" RU("X ещё раз: забыть %s") },
	[S_WIFI_KEY]        = { "Network key" RU("Ключ сети") },
	[S_WIFI_KEY_SHORT]  = { "The key has 8 to 63 characters" RU("В ключе от 8 до 63 символов") },
	[S_WIFI_JOINED]     = { "Connected" RU("Подключено") },
	[S_WIFI_WRONG_KEY]  = { "Wrong key" RU("Неверный ключ") },
	[S_WIFI_FAILED]     = { "Could not connect" RU("Не удалось подключиться") },
	[S_QUIT_HOLD]       = { "Keep holding to quit" RU("Удерживайте, чтобы выйти") },
	[S_POWER_HOLD]      = { "Keep holding for the power menu" RU("Удерживайте для меню питания") },
	[S_CLOSE_GAME]      = { "Close the game" RU("Закрыть игру") },
	[S_GAME_CLOSE_ASK_FMT] = { "Close %s?\nWhat has not been saved in it is lost."
				   RU("Закрыть игру «%s»?\nНесохранённое в ней будет потеряно.") },
	[S_GAME_MINIMIZED_FMT] = { "%s is minimised.\nClose it and start %s?"
				   RU("Игра «%s» свёрнута.\nЗакрыть её и запустить «%s»?") },
	[S_CANCEL]          = { "Cancel" RU("Отмена") },
	[S_CLOSE_AND_START] = { "Close and start" RU("Закрыть и запустить") },
	[S_USB_DISK]        = { "USB disk" RU("USB-диск") },
	[S_USB_DISK_STARTING] = { "Giving the games card to the computer..."
				  RU("Подключаю карту с играми к компьютеру…") },
	[S_USB_DISK_STOPPING] = { "Taking the disk back and checking the card..."
				  RU("Отключаю диск и проверяю карту…") },
	[S_USB_DISK_NO_HOST] = { "Connect the console to a computer with a USB-C cable: "
				 "the games card shows up there as the disk GAMES."
				 RU("Подключите приставку к компьютеру кабелем USB-C: "
				    "карта с играми появится там как диск GAMES.") },
	[S_USB_DISK_SHARED] = { "The games card is with the computer now: the disk GAMES. The console shows "
				"no games until the disk is disconnected.\n\n"
				"Copy the games onto it (the folders heroes3, halflife, doom), then eject the "
				"disk on the computer: the console takes it back by itself."
				RU("Карта с играми сейчас у компьютера: это диск GAMES. На приставке игр не "
				   "видно, пока диск не отключён.\n\n"
				   "Скопируйте на него игры (папки heroes3, halflife, doom), затем извлеките "
				   "диск на компьютере: приставка заберёт его сама.") },
	[S_USB_DISK_SHARED_INSTALL] = { "The games card is with the computer now: the disk GAMES. The console "
					"shows no games until the disk is disconnected.\n\n"
					"Copy a game's GOG installer or the game's folder into its install folder "
					"(more in \"Руководство.html\" on it), then eject the disk on the computer: "
					"the console takes it back by itself."
					RU("Карта с играми сейчас у компьютера: это диск GAMES. На приставке игр не "
					   "видно, пока диск не отключён.\n\n"
					   "Скопируйте в папку install установщик игры из GOG или папку игры "
					   "(подробно — «Руководство.html» на диске), затем извлеките диск на "
					   "компьютере: приставка заберёт его сама.") },
	[S_USB_DISK_EJECTED_INSTALL] = { "The disk was ejected on the computer: the card is back on the console. "
					 "To install the games copied, open \"Install games\" (the \"+\" round "
					 "button of the home screen)."
					 RU("Диск извлечён на компьютере: карта снова на приставке. Чтобы установить "
					    "скопированные игры, откройте «Установка игр» (круглая кнопка «+» на "
					    "главном экране).") },
	[S_USB_DISK_AGAIN]  = { "Eject the disk on the computer first.\nB again: disconnect anyway"
				RU("Сначала извлеките диск на компьютере.\n"
				   "B ещё раз: отключить всё равно") },
	[S_USB_DISK_EJECTED] = { "The disk was ejected on the computer: the card is back on the console, "
				 "the games are there."
				 RU("Диск извлечён на компьютере: карта снова на приставке, игры на месте.") },
	[S_USB_DISK_GIVEN_BACK] = { "The disk is disconnected: the games are back on the console."
				    RU("Диск отключён: игры снова на приставке.") },
	[S_USB_DISK_BUSY]   = { "The games card is in use: close the game and try again."
				RU("Карта с играми занята: закройте игру и попробуйте снова.") },
	[S_USB_DISK_FAILED] = { "Could not give the games card to the computer."
				RU("Не удалось подключить карту с играми к компьютеру.") },
	[S_USB_DISK_UNAVAILABLE] = { "Not available on this device."
				     RU("На этом устройстве недоступно.") },
	[S_USB_DISK_HINT_WAIT]   = { "Wait a few seconds: the buttons do nothing meanwhile"
				     RU("Подождите несколько секунд: кнопки пока не действуют") },
	[S_USB_DISK_HINT_EJECT]  = { "Before disconnecting, eject the disk on the computer"
				     RU("Перед отключением извлеките диск на компьютере") },
	[S_USB_DISK_DISCONNECT]  = { "Disconnect" RU("Отключить") },
	[S_USB_DISK_CONNECT]     = { "Connect again" RU("Подключить снова") },
	[S_USB_DISK_AWAY]        = { "The games card is connected to the computer"
				     RU("Карта с играми подключена к компьютеру") },
	[S_USB_DISK_AWAY_BACK]   = { "The games card is coming back from the computer..."
				     RU("Карта с играми возвращается от компьютера…") },
	[S_USB_DISK_STUCK]       = { "Could not take the games card back from the computer: the console does not see "
				     "its games. A: try again; if that does not help, restart the console."
				     RU("Не удалось забрать карту с играми у компьютера: приставка не видит игры. "
					"A — попробовать ещё раз; не выходит — перезагрузите приставку.") },
	[S_USB_DISK_RETRY]       = { "Try again" RU("Повторить") },
	[S_USB_DISK_AWAY_STUCK]  = { "The games card is not back from the computer: USB disk, A"
				     RU("Карта с играми не вернулась от компьютера: «USB-диск», A") },
	[S_GAME_CARD_AWAY]       = { "The games card is with the computer: disconnect the USB disk first"
				     RU("Карта с играми у компьютера: сначала отключите USB-диск") },
	[S_OPT_DATA_NOT_OWN]     = { "These saves cannot be deleted: their folder is not this game's alone"
				     RU("Эти сохранения удалить нельзя: их каталог не только этой игры") },
	[S_OPT_SAVES_SHARED]     = { "not its own" RU("не только её") },
	[S_OPT_SAVES_SHARED_HINT] = { "Its saves' folder is shared: not deleted here" RU("Каталог сохранений общий: не удаляется") },
	[S_POWER_DELETING]       = { "A game is being deleted: wait" RU("Идёт удаление игры, подождите") },
	[S_OPT_DEL_NO_FOLDER]    = { "This game cannot be deleted: it has no folder of its own"
				     RU("Эту игру удалить нельзя: у неё нет своей папки") },
	[S_GAMES_NOT_ALL_FMT]    = { "Not all games shown: the first %d" RU("Показаны не все игры: первые %d") },
	[S_POWER_CARD_AWAY]      = { "The games card is with the computer: disconnect the disk first"
				     RU("Карта с играми у компьютера: сначала отключите диск") },
	[S_HOME_START]      = { "Play" RU("Играть") },
	[S_HOME_OPEN]       = { "Open" RU("Открыть") },
	[S_HOME_RESUME]     = { "Resume" RU("Продолжить") },
	[S_HOME_NO_GAMES]   = { "No games yet" RU("Игр пока нет") },
	[S_LIBRARY]         = { "All games" RU("Все игры") },
	[S_HOME_NOT_INSTALLED] = { "not installed" RU("не установлена") },
	[S_SET_SCREEN]      = { "Screen" RU("Экран") },
	[S_SET_SOUND]       = { "Sound" RU("Звук") },
	[S_SET_INTERNET]    = { "Wi-Fi" },
	[S_SET_SYSTEM]      = { "System" RU("Система") },
	[S_IP_ADDRESS]      = { "IP address" RU("IP-адрес") },
	[S_DEVICE]          = { "Device" RU("Устройство") },
	[S_BATTERY]         = { "Battery" RU("Батарея") },
	[S_CHARGING]        = { "charging" RU("заряжается") },
	[S_BACK]            = { "Back" RU("Назад") },
	[S_OK]              = { "OK" },
	[S_CHANGE]          = { "Change" RU("Изменить") },
	[S_SET_GAMES]       = { "Games" RU("Игры") },
	[S_PAD_TRIGGERS]    = { "Pad triggers" RU("Курки геймпада") },
	[S_PAD_TRIGGERS_NORMAL] = { "Normal" RU("Обычные") },
	[S_PAD_TRIGGERS_SWAPPED] = { "Swapped" RU("Наоборот") },
	[S_ON]              = { "On" RU("Вкл.") },
	[S_OFF]             = { "Off" RU("Выкл.") },
	[S_CALIBRATE]       = { "Calibrate" RU("Калибровка") },
	[S_CONNECT]         = { "Connect" RU("Подключиться") },
	[S_FORGET]          = { "Forget" RU("Забыть") },
	[S_CONTROLS]        = { "Controls" RU("Управление") },
	[S_RESET]           = { "Reset all" RU("Сбросить") },
	[S_DEFAULT]         = { "Reset" RU("Сброс") },
	[S_CONTROLS_RESET_ALL] = { "Defaults" RU("По умолчанию") },
	[S_STREAM]          = { "Stream (RTSP)" RU("Трансляция (RTSP)") },
	[S_STREAM_FAILED]   = { "did not start" RU("не запустилась") },
	[S_STREAM_URL]      = { "Stream's address" RU("Адрес трансляции") },
	[S_LEFT_STICK]      = { "Left stick" RU("Левый стик") },
	[S_RIGHT_STICK]     = { "Right stick" RU("Правый стик") },
	[S_DEAD_ZONE]       = { "Dead zone" RU("Мёртвая зона") },
	[S_DEAD_ZONE_DOWN]  = { "Dead zone down" RU("Мёртвая зона вниз") },
	[S_SENSITIVITY]     = { "Sensitivity" RU("Чувствительность") },
	[S_SNAPBACK]        = { "Snap back" RU("Возврат в центр") },
	[S_TOUCH_FILTER]    = { "Touch filter" RU("Фильтр касаний") },
	[S_SAVE]            = { "Save" RU("Сохранить") },
	[S_STICK_TUNE_SAVED] = { "Stick settings saved" RU("Настройки стиков сохранены") },
	[S_INVERT_X]        = { "invert X" RU("инверсия X") },
	[S_INVERT_Y]        = { "invert Y" RU("инверсия Y") },
	[S_BATTERY_PLUG_IN] = { "Plug the charger in" RU("Подключите зарядку") },
	[S_HIBERNATE]       = { "Hibernation" RU("Гибернация") },
	[S_DATE_TIME]       = { "Date and time" RU("Дата и время") },
	[S_FIELD]           = { "Field" RU("Поле") },
	[S_GPU_TOP]         = { "GPU top clock" RU("Частота GPU") },
	[S_MHZ_FMT]         = { "%d MHz" RU("%d МГц") },
	[S_CHARGE_LIMIT]    = { "Charge limit" RU("Предел заряда") },
	[S_BATT_LEVEL]      = { "Level" RU("Заряд") },
	[S_SET_DEVICES]     = { "Devices" RU("Устройства") },
	[S_CLOSE]           = { "Close" RU("Закрыть") },
	[S_STICK_SENS]      = { "sensitivity" RU("чувствительность") },
	[S_MOTION]          = { "Motion sensor" RU("Датчик движения") },
	[S_MOTION_NONE]     = { "Not connected: plug the motion sensor into the USB port"
				RU("Не подключён: вставьте датчик движения в USB") },
	[S_MOTION_RATE_FMT] = { "Connected: %s, %d Hz" RU("Подключён: %s, %d Гц") },
	[S_MOTION_ZERO_WAIT] = { "Put the device down for a second: the gyro's zero is measured"
				 RU("Положите консоль на секунду: нужно измерить ноль гироскопа") },
	[S_MOTION_ZERO_OK]  = { "Gyro zero measured" RU("Ноль гироскопа измерен") },
	[S_MOTION_AXES_NONE] = { "Up and down not calibrated: only left and right turn"
				 RU("Вверх-вниз не откалиброван: работает только влево-вправо") },
	[S_MOTION_AXES_OK]  = { "Up and down calibrated" RU("Вверх-вниз откалиброван") },
	[S_MOTION_CAL_STILL] = { "Put the device on a table and do not touch it"
				 RU("Положите консоль на стол и не трогайте") },
	[S_MOTION_CAL_TILT] = { "Now hold it as in a game and tilt its top towards you"
				RU("Теперь возьмите её как в игре и наклоните верхним краем к себе") },
	[S_MOTION_CAL_TURNED] = { "That was a turn, not a tilt: once more"
				  RU("Это был поворот, а не наклон: ещё раз") },
	[S_MOTION_CAL_DONE] = { "Motion sensor calibrated" RU("Датчик движения откалиброван") },
	[S_MOTION_CAL_NONE] = { "Calibration removed" RU("Калибровка удалена") },
	[S_PLUGGED]         = { "Plugged in" RU("Подкл.") },
	[S_UNPLUGGED]       = { "Unplugged" RU("Откл.") },
	[S_GYRO_INVERT_X]   = { "Invert X" RU("Инверсия X") },
	[S_GYRO_INVERT_Y]   = { "Invert Y" RU("Инверсия Y") },
	[S_MOTION_NO_ACCEL] = { "No accelerometer: its axes come from the calibration"
				RU("Нет акселерометра: оси задаёт калибровка") },
	[S_MOTION_NO_GYRO]  = { "No gyro: only up and down, by the tilt"
				RU("Нет гироскопа: только вверх-вниз, по наклону") },
	[S_MOTION_NO_AIM]   = { "Neither a gyro nor an accelerometer: no aiming"
				RU("Нет ни гироскопа, ни акселерометра: прицел недоступен") },
	[S_MOTION_AXES_NEEDED] = { "Not calibrated: aiming after the calibration (A)"
				   RU("Не откалиброван: прицел заработает после калибровки (A)") },
	[S_MOTION_CAL_TURN] = { "Now turn it to the left" RU("Теперь поверните её влево") },
	[S_MOTION_CAL_TILTED] = { "That was a tilt, not a turn: once more"
				  RU("Это был наклон, а не поворот: ещё раз") },
	[S_CTL_LCLICK]      = { "left click" RU("левый клик") },
	[S_CTL_RCLICK]      = { "right click" RU("правый клик") },
	[S_CTL_MCLICK]      = { "middle click" RU("средний клик") },
	[S_CTL_WHEEL_UP]    = { "wheel up" RU("колесо вверх") },
	[S_CTL_WHEEL_DOWN]  = { "wheel down" RU("колесо вниз") },
	[S_CTL_MAGNIFY]     = { "magnifier" RU("лупа") },
	[S_CTL_SPACE]       = { "Space" RU("Пробел") },
	[S_CTL_UP]          = { "Up" RU("Вверх") },
	[S_CTL_DOWN]        = { "Down" RU("Вниз") },
	[S_CTL_LEFT]        = { "Left" RU("Влево") },
	[S_CTL_RIGHT]       = { "Right" RU("Вправо") },
	[S_CTL_MOUSE]       = { "mouse" RU("мышь") },
	[S_CTL_ARROWS]      = { "arrow keys" RU("стрелки") },
	[S_CTL_WHEEL]       = { "mouse wheel" RU("колесо мыши") },
	[S_CTL_NUMPAD]      = { "numeric keypad" RU("цифровой блок") },
	[S_CTL_TURN]        = { "turning" RU("поворот") },
	[S_CTL_SCROLL]      = { "map scrolling" RU("прокрутка карты") },
	[S_CTL_CURSOR]      = { "cursor" RU("курсор") },
	[S_CTL_PAD]         = { "gamepad" RU("геймпад") },
	[S_DOOM_FIRE]       = { "fire" RU("огонь") },
	[S_DOOM_USE]        = { "use, choose" RU("открыть, выбор") },
	[S_DOOM_RUN]        = { "run (D-pad), back" RU("бег (крестовиной), назад") },
	[S_DOOM_WEAPON]     = { "next weapon" RU("следующее оружие") },
	[S_DOOM_STRAFE_L]   = { "step left" RU("шаг влево") },
	[S_DOOM_STRAFE_R]   = { "step right" RU("шаг вправо") },
	[S_DOOM_MAP]        = { "map" RU("карта") },
	[S_DOOM_MENU]       = { "menu" RU("меню") },
	[S_DOOM_QUICK_SAVE] = { "quick save" RU("быстрое сохранение") },
	[S_DOOM_QUICK_LOAD] = { "quick load" RU("быстрая загрузка") },
	[S_DOOM_PREV_WEAPON] = { "previous weapon" RU("прошлое оружие") },
	[S_DOOM_FORWARD]    = { "forward" RU("вперёд") },
	[S_DOOM_BACK]       = { "back" RU("назад") },
	[S_DOOM_TURN]       = { "turn" RU("поворот") },
	[S_DOOM_TURN_WALK]  = { "turn, walk" RU("поворот, ходьба") },
	[S_H3_RCLICK]       = { "right click (hold: info)" RU("правый клик (держать — подсказка)") },
	[S_H3_HERO_OK]      = { "open the hero, OK" RU("открыть героя, OK") },
	[S_H3_CTRL]         = { "one creature off (hold)" RU("одно существо (держать)") },
	[S_H3_SHIFT]        = { "split evenly (hold)" RU("поровну (держать)") },
	[S_H3_CANCEL]       = { "cancel (Esc)" RU("отмена (Esc)") },
	[S_H3_OPTIONS]      = { "options" RU("настройки") },
	[S_H3_END_TURN]     = { "end turn, auto battle" RU("конец хода, автобой") },
	[S_H3_WAIT]         = { "wait (battle), next town" RU("ждать (бой), следующий город") },
	[S_H3_SPELL]        = { "cast a spell" RU("колдовать") },
	[S_H3_SCROLL_ROWS]  = { "map scrolling; in lists: the row" RU("прокрутка карты; в списках — строка") },
	[S_H3_NEXT_HERO]    = { "next hero, defend" RU("следующий герой, защита") },
	[S_H3_OK]           = { "OK, accept" RU("OK, принять") },
	[S_HL_MOVE]         = { "walk" RU("ходьба") },
	[S_HL_LOOK]         = { "look" RU("обзор") },
	[S_HL_JUMP]         = { "jump" RU("прыжок") },
	[S_HL_USE]          = { "use" RU("использовать") },
	[S_HL_RELOAD]       = { "reload" RU("перезарядка") },
	[S_HL_FLASHLIGHT]   = { "flashlight" RU("фонарик") },
	[S_HL_DUCK]         = { "crouch" RU("присесть") },
	[S_HL_FIRE]         = { "fire" RU("огонь") },
	[S_HL_FIRE2]        = { "alt fire" RU("доп. огонь") },
	[S_HL_WALK]         = { "walk slowly" RU("шагом") },
	[S_HL_SPRAY]        = { "spray" RU("граффити") },
	[S_HL_LAST_WEAPON]  = { "last weapon used" RU("последнее оружие") },
	[S_HL_PREV_WEAPON]  = { "previous weapon" RU("прошлое оружие") },
	[S_HL_NEXT_WEAPON]  = { "next weapon" RU("следующее оружие") },
	[S_HL_QUICK_SAVE]   = { "quick save" RU("быстрое сохранение") },
	[S_HL_QUICK_LOAD]   = { "quick load" RU("быстрая загрузка") },
	[S_HL_MENU]         = { "menu" RU("меню") },
	[S_HL_PAUSE]        = { "pause" RU("пауза") },
	[S_HL_SCORES]       = { "scores" RU("счёт") },
	[S_HL_FORWARD]      = { "forward" RU("вперёд") },
	[S_HL_BACK]         = { "back" RU("назад") },
	[S_HL_LEFT]         = { "strafe left" RU("шаг влево") },
	[S_HL_RIGHT]        = { "strafe right" RU("шаг вправо") },
	[S_FILES]           = { "Files" RU("Файлы") },
	[S_FILES_UP]        = { "Up" RU("Выше") },
	[S_FILES_MENU]      = { "Menu" RU("Меню") },
	[S_FILES_MARK]      = { "Mark" RU("Отметить") },
	[S_FILES_PANEL]     = { "Panel" RU("Панель") },
	[S_FILES_EMPTY]     = { "Empty" RU("Пусто") },
	[S_FILES_ITEMS_FMT] = { "%d items" RU("%d шт.") },
	[S_FILES_MARKED_FMT] = { "%d marked" RU("отмечено: %d") },
	[S_FILES_EDIT]      = { "Edit" RU("Редактировать") },
	[S_FILES_VIEW]      = { "View" RU("Просмотр") },
	[S_FILES_COPY]      = { "Copy to the other panel" RU("Копировать в другую панель") },
	[S_FILES_MOVE]      = { "Move to the other panel" RU("Переместить в другую панель") },
	[S_FILES_RENAME]    = { "Rename" RU("Переименовать") },
	[S_FILES_DELETE]    = { "Delete" RU("Удалить") },
	[S_FILES_NEW_DIR]   = { "New folder" RU("Новая папка") },
	[S_FILES_NEW_FILE]  = { "New file" RU("Новый файл") },
	[S_FILES_MARK_ALL]  = { "Mark all" RU("Отметить все") },
	[S_FILES_UNMARK]    = { "Unmark all" RU("Снять отметки") },
	[S_FILES_SAME_DIR]  = { "Open this folder in the other panel"
				RU("Открыть эту папку в другой панели") },
	[S_FILES_EXIT]      = { "Close the file manager" RU("Закрыть файловый менеджер") },
	[S_FILES_DELETE_ASK_FMT] = { "Delete %s?" RU("Удалить %s?") },
	[S_FILES_REPLACE_ASK_FMT] = { "%s is there already. Replace?"
				      RU("%s там уже есть. Заменить?") },
	[S_FILES_YES]       = { "Yes" RU("Да") },
	[S_FILES_NO]        = { "No" RU("Нет") },
	[S_FILES_NAME]      = { "Name" RU("Имя") },
	[S_FILES_COPYING]   = { "Copying" RU("Копирование") },
	[S_FILES_MOVING]    = { "Moving" RU("Перемещение") },
	[S_FILES_DELETING]  = { "Deleting" RU("Удаление") },
	[S_FILES_WORKING]   = { "Working" RU("Выполняется") },
	[S_FILES_SAVING]    = { "Saving" RU("Сохранение") },
	[S_FILES_CANCELLED] = { "Cancelled" RU("Отменено") },
	[S_FILES_SAVED]     = { "Saved" RU("Сохранено") },
	[S_FILES_SIZE]      = { "Size" RU("Размер") },
	[S_FILES_SIZING]    = { "Counting the size" RU("Подсчёт размера") },
	[S_FILES_SIZE_BYTES_FMT] = { "Size: %s (%s bytes)" RU("Размер: %s (%s байт)") },
	[S_FILES_SIZE_DISK_FMT] = { "On the disk: %s" RU("На диске: %s") },
	[S_FILES_SIZE_COUNT_FMT] = { "Files: %d, folders: %d" RU("Файлов: %d, папок: %d") },
	[S_FILES_SIZE_UNREADABLE_FMT] = { "Not read: %d (no access): it is bigger than that"
					 RU("Не прочитано: %d (нет доступа): на деле больше") },
	[S_FILES_FAILED_FMT] = { "%s: %s" },
	[S_FILES_ERR_ROFS]  = { "read-only file system" RU("файловая система только для чтения") },
	[S_FILES_ERR_NOSPC] = { "no space left" RU("нет места") },
	[S_FILES_ERR_EXIST] = { "already there" RU("уже есть") },
	[S_FILES_ERR_ACCES] = { "not allowed" RU("нет доступа") },
	[S_FILES_ERR_NOTEMPTY] = { "the folder is not empty" RU("папка не пуста") },
	[S_FILES_ERR_INVAL] = { "not possible (into itself, a bad name)"
				RU("нельзя (в саму себя, плохое имя)") },
	[S_FILES_ERR_NOENT] = { "not found" RU("не найден") },
	[S_FILES_ERR_BIG]   = { "too big for the editor" RU("слишком большой для редактора") },
	[S_FILES_ERR_BINARY] = { "not a text file" RU("не текстовый файл") },
	[S_FILES_ERR_BUSY]  = { "busy" RU("занят") },
	[S_EDITOR_NEWLINE]  = { "Enter" RU("Ввод") },
	[S_EDITOR_ERASE]    = { "Erase" RU("Стереть") },
	[S_EDITOR_KEYBOARD] = { "Keys" RU("Клавиши") },
	[S_EDITOR_SAVE]     = { "Save" RU("Сохранить") },
	[S_EDITOR_CLOSE]    = { "Close" RU("Закрыть") },
	[S_EDITOR_TYPE]     = { "Type" RU("Ввод") },
	[S_EDITOR_HIDE]     = { "Hide" RU("Скрыть") },
	[S_EDITOR_READ_ONLY] = { "read only" RU("только чтение") },
	[S_EDITOR_SAVE_ASK] = { "Save the changes?" RU("Сохранить изменения?") },
	[S_EDITOR_DISCARD]  = { "Discard" RU("Не сохранять") },
	[S_EDITOR_READ_ONLY_TOAST] = { "The file is read only" RU("Файл только для чтения") },
	[S_EDITOR_NOT_UTF8] = { "%s: not in UTF-8 nor CP1251, not opened (letters would be lost)"
				RU("%s: не в UTF-8 и не в CP1251, не открыт (буквы потерялись бы)") },
	[S_EDITOR_NOT_CP1251] = { "Not saved: a character has no place in CP1251, the file's encoding"
				  RU("Не сохранено: символа нет в CP1251, кодировке файла") },
	[S_MEDIA]           = { "Viewer" RU("Просмотр") },
	[S_MEDIA_PREV]      = { "Previous" RU("Пред.") },
	[S_MEDIA_NEXT]      = { "Next" RU("След.") },
	[S_MEDIA_ZOOM_IN]   = { "Bigger" RU("Крупнее") },
	[S_MEDIA_ZOOM_OUT]  = { "Smaller" RU("Мельче") },
	[S_MEDIA_TURN]      = { "Turn" RU("Повернуть") },
	[S_MEDIA_MOVE]      = { "Move" RU("Сдвиг") },
	[S_MEDIA_STEP]      = { "Files" RU("Листать") },
	[S_MEDIA_PLAY]      = { "Play" RU("Играть") },
	[S_MEDIA_PAUSE]     = { "Pause" RU("Пауза") },
	[S_MEDIA_AGAIN]     = { "Again" RU("Сначала") },
	[S_MEDIA_SEEK]      = { "10 s" RU("10 с") },
	[S_MEDIA_CANNOT]    = { "Cannot show this file" RU("Не удаётся показать файл") },
	[S_MEDIA_OPENING]   = { "Opening…" RU("Открывается…") },
	[S_MEDIA_NO_PLAYER] = { "The player (bare_app_media) is not installed"
				RU("Проигрыватель (bare_app_media) не установлен") },
	[S_MEDIA_GAME_ASK]  = { "The minimised game will be closed. Open the file?"
				RU("Свёрнутая игра будет закрыта. Открыть файл?") },
	[S_OPTIONS]         = { "Options" RU("Опции") },
	[S_FPS_LIMIT]       = { "Frame limit" RU("Предел кадров") },
	[S_FPS_FMT]         = { "%d FPS" RU("%d FPS") },
	/* the hint line (invariant 11): one line on every screen, 480 wide too */
	[S_FPS_HINT_FMT]    = { "Recommended: %s; fewer: a longer battery"
				RU("Рекомендуется: %s; меньше — дольше батарея") },
	[S_FPS_NONE]        = { "no limit" RU("без предела") },
	[S_OPT_CONTROLS_HINT] = { "The game's buttons and sticks" RU("Кнопки и стики для этой игры") },
	[S_OPT_RESTORE_HINT] = { "Copies of its saves, on the card and in memory"
				 RU("Копии сохранений на карте и в памяти") },
	[S_OPT_COPY_HINT]   = { "A: this copy back in place of its saves" RU("A — вернуть сохранения из этой копии") },
	[S_OPT_LAYER_HINT]  = { "The recipe as it was installed" RU("Рецепт игры — как при установке") },
	[S_OPT_DEL_GAME_HINT] = { "Its files on the card go, its saves stay"
				  RU("Файлы игры удалятся, сохранения останутся") },
	[S_OPT_DEL_DATA_HINT] = { "Its saves and settings go: it starts afresh"
				  RU("Сохранения и настройки удалятся, игра — с начала") },
	[S_CTL_HINT_BUTTON] = { "The button the game gets for it" RU("Кнопка, которую получает игра") },
	[S_CTL_HINT_INVERT] = { "The game gets this axis turned over" RU("Игра получает эту ось наоборот") },
	[S_CTL_HINT_SENS]   = { "How fast the stick turns in this game" RU("Скорость стика в этой игре") },
	[S_CTL_HINT_GYRO]   = { "Aiming by turning the device" RU("Прицел поворотом приставки") },
	[S_CTL_HINT_GYRO_SENS] = { "How far the view turns with the device"
				   RU("Насколько поворачивается вид за приставкой") },
	[S_CTL_HINT_RESET]  = { "Every row back as the game has it" RU("Все строки — как задумано для игры") },
	[S_UPD_HINT_RUNNING] = { "Use the device meanwhile, but do not turn it off"
				 RU("Приставкой можно пользоваться, но не выключайте её") },
	[S_UPD_HINT_RESTART] = { "The new system starts after the restart" RU("Новая система запустится после перезагрузки") },
	[S_UPD_HINT_INSTALL] = { "Installed beside: the system now is not changed"
				 RU("Ставится рядом: нынешняя система не меняется") },
	[S_UPD_HINT_ROLLBACK] = { "The system before starts again" RU("Снова запустится прежняя система") },
	[S_INST_HINT_HOW]   = { "Copy a game into the card's install folder (USB disk)"
				RU("Скопируйте игру в папку install на карте (USB-диск)") },
	[S_WEB_HINT_MODE]   = { "When the site runs: always, automatic or off"
				RU("Когда сайт работает: всегда, автоматически, нет") },
	[S_WEB_HINT_PIN]    = { "A: a new PIN, the old one stops working"
				RU("A — новый PIN, старый перестанет работать") },
	[S_MOTION_HINT_SENS] = { "How fast the view turns, in every game" RU("Скорость поворота вида во всех играх") },
	[S_MOTION_HINT_INVERT_X] = { "Left and right swapped, in every game"
				     RU("Влево и вправо наоборот во всех играх") },
	[S_MOTION_HINT_INVERT_Y] = { "Up and down swapped, in every game" RU("Вверх и вниз наоборот во всех играх") },
	[S_MOTION_CENTRE]   = { "Centre" RU("В центр") },
	[S_MOTION_CAL_CLEAR] = { "Uncalibrate" RU("Обнулить") },
	[S_FILES_CARD_ASK]  = { "The games card is read only. Allow writing to it? (while this screen is open)"
				RU("Карта с играми открыта только для чтения. Разрешить запись на неё? (пока открыт этот экран)") },
	[S_DOOM_MOVE]       = { "walk, step aside (all the way: run)" RU("ходьба, шаг в сторону (до упора — бег)") },
	[S_TASKS]           = { "Task manager" RU("Диспетчер задач") },
	[S_TASKS_THREADS]   = { "Threads" RU("Потоки") },
	[S_TASKS_PROCS]     = { "Processes" RU("Процессы") },
	[S_TASKS_READING]   = { "Reading…" RU("Чтение…") },
	[S_TASKS_SCROLL]    = { "Scroll" RU("Листать") },
	[S_TASKS_TOTALS_FMT] = { "%d processes, %d threads, %d running"
				 RU("Процессов %d, потоков %d, выполняются %d") },
	[S_TASKS_COL_THREAD] = { "Thread" RU("Поток") },
	[S_TASKS_COL_PROC]  = { "Process" RU("Процесс") },
	[S_TASKS_COL_CORE]  = { "Core" RU("Ядро") },
	[S_TASKS_COL_MEM]   = { "Memory" RU("Память") },
	[S_TASKS_COL_NTHREADS] = { "Thr." RU("Пот.") },
	[S_TASKS_MEM]       = { "RAM" RU("ОЗУ") },
	[S_TASKS_SWAP]      = { "Swap" RU("Своп") },
	[S_BATT]            = { "Battery" RU("Аккумулятор") },
	[S_BATT_NONE]       = { "No battery" RU("Нет аккумулятора") },
	[S_BATT_READING]    = { "Reading…" RU("Чтение…") },
	[S_BATT_TAB_LEVEL]  = { "Charge" RU("Заряд") },
	[S_BATT_TAB_CURRENT] = { "Current" RU("Ток") },
	[S_BATT_TAB_USE]    = { "Usage" RU("Расход") },
	[S_BATT_TABS]       = { "Tabs" RU("Вкладки") },
	[S_BATT_DISCHARGING] = { "Discharging" RU("Разряжается") },
	[S_BATT_CHARGING]   = { "Charging" RU("Заряжается") },
	[S_BATT_FULL]       = { "Charged" RU("Заряжен") },
	[S_BATT_ON_CHARGER] = { "On the charger" RU("От зарядного") },
	[S_BATT_REMAIN_FMT] = { "~%s left" RU("осталось ~%s") },
	[S_BATT_SINCE_FULL] = { "Since the full charge" RU("С полной зарядки") },
	[S_BATT_SINCE_FMT]  = { "Since %s" RU("С %s") },
	[S_BATT_SCREEN]     = { "Screen" RU("Экран") },
	[S_BATT_GAME]       = { "Game" RU("Игра") },
	[S_BATT_CHARGE]     = { "Charger" RU("Зарядка") },
	[S_BATT_ASLEEP]     = { "asleep" RU("сон") },
	[S_BATT_USED]       = { "used" RU("израсходовано") },
	[S_BATT_SCREEN_ON]  = { "screen on" RU("экран") },
	[S_BATT_NOW]        = { "Now" RU("Сейчас") },
	[S_BATT_AVG_FMT]    = { "%d min" RU("за %d мин") },
	[S_BATT_MIN]        = { "Min" RU("Мин.") },
	[S_BATT_MAX]        = { "Max" RU("Макс.") },
	[S_BATT_DRAWN_AXIS] = { "Drawn from the battery, mA" RU("Ток из аккумулятора, мА") },
	[S_BATT_USES]       = { "Measured" RU("Измерено") },
	[S_BATT_PROCS]      = { "Processes (estimate)" RU("Процессы (оценка)") },
	[S_BATT_MENU]       = { "Menu" RU("Меню") },
	[S_BATT_SCREEN_OFF] = { "Screen off" RU("Экран выключен") },
	[S_BATT_SLEEP]      = { "Sleep" RU("Сон") },
	[S_BATT_OFF]        = { "Switched off" RU("Выключено") },
	[S_BATT_IDLE]       = { "Idle: screen, system" RU("Простой: экран, система") },
	[S_BATT_KERNEL]     = { "Kernel" RU("Ядро") },
	[S_BATT_OTHER]      = { "Others" RU("Прочие") },
	[S_BATT_COL_TIME]   = { "Time" RU("Время") },
	[S_BATT_COL_CPU]    = { "CPU" RU("ЦП") },
	[S_BATT_NOTHING]    = { "Not used off the charger yet" RU("Без зарядного ещё не работал") },
	[S_UNIT_MA]         = { "mA" RU("мА") },
	[S_UNIT_MAH]        = { "mAh" RU("мАч") },
	[S_UNIT_V]          = { "V" RU("В") },
	[S_UNIT_W]          = { "W" RU("Вт") },
	[S_UNIT_H]          = { "h" RU("ч") },
	[S_UNIT_MIN]        = { "min" RU("мин") },
	[S_UNIT_S]          = { "s" RU("с") },
	[S_POWER]           = { "Power" RU("Питание") },
	[S_POWER_SLEEP]     = { "Sleep" RU("Спящий режим") },
	[S_POWER_RESTART]   = { "Restart" RU("Перезагрузка") },
	[S_POWER_OFF]       = { "Turn off" RU("Выключение") },
	[S_POWER_PICK]      = { "Choose" RU("Выбрать") },
	[S_LOCK_SCREEN]     = { "Lock screen" RU("Экран блокировки") },
	[S_SYSMON]          = { "System monitor" RU("Системный монитор") },
	[S_SYSMON_FULL]     = { "Detailed" RU("Подробно") },
	[S_SYSMON_FRAMES]   = { "FPS only" RU("Только FPS") },
	[S_BATT_DRAWING]    = { "discharge" RU("разряд") },
	[S_BATT_CHARGING_CUR] = { "charge" RU("заряд") },
	[S_BATT_CURRENT]    = { "current" RU("ток") },
	[S_BATT_VOLTAGE]    = { "voltage" RU("напряжение") },
	[S_BATT_POWER]      = { "power" RU("мощность") },
	[S_BATT_CAPACITY]   = { "capacity" RU("ёмкость") },
	[S_BATT_ZOOM]       = { "Zoom" RU("Масштаб") },
	[S_BATT_ZOOM_FMT]   = { "Zoom: %s" RU("Масштаб: %s") },
	[S_BATT_ZOOM_SINCE] = { "since the full charge" RU("с полной зарядки") },
	[S_BATT_ZOOM_ALL_FMT] = { "all of it, %s" RU("вся история, %s") },
	[S_BATT_TIME]       = { "Time" RU("Время") },
	[S_BATT_OFF_CHARGER] = { "off the charger" RU("без зарядного") },
	[S_BATT_TO_FULL_FMT] = { "full in ~%s" RU("до полного ~%s") },
	[S_AUTO_SLEEP]      = { "Auto sleep" RU("Автоматический сон") },
	[S_AUTO_SLEEP_FMT]  = { "after %d min" RU("через %d мин") },
	[S_LOCK_HINT]       = { "Press any button three times" RU("Нажмите любую кнопку три раза") },
	[S_LOCK_DATE_FMT]   = { "%s, %d %s" RU("%s, %d %s") },
	[S_SUNDAY]          = { "Sunday" RU("Воскресенье") },
	[S_MONDAY]          = { "Monday" RU("Понедельник") },
	[S_TUESDAY]         = { "Tuesday" RU("Вторник") },
	[S_WEDNESDAY]       = { "Wednesday" RU("Среда") },
	[S_THURSDAY]        = { "Thursday" RU("Четверг") },
	[S_FRIDAY]          = { "Friday" RU("Пятница") },
	[S_SATURDAY]        = { "Saturday" RU("Суббота") },
	[S_JANUARY]         = { "January" RU("января") },
	[S_FEBRUARY]        = { "February" RU("февраля") },
	[S_MARCH]           = { "March" RU("марта") },
	[S_APRIL]           = { "April" RU("апреля") },
	[S_MAY]             = { "May" RU("мая") },
	[S_JUNE]            = { "June" RU("июня") },
	[S_JULY]            = { "July" RU("июля") },
	[S_AUGUST]          = { "August" RU("августа") },
	[S_SEPTEMBER]       = { "September" RU("сентября") },
	[S_OCTOBER]         = { "October" RU("октября") },
	[S_NOVEMBER]        = { "November" RU("ноября") },
	[S_DECEMBER]        = { "December" RU("декабря") },
	[S_BT]              = { "Bluetooth" },
	[S_BT_CONNECTED_N_FMT] = { "connected: %d" RU("подключено: %d") },
	[S_BT_ADAPTER]      = { "Adapter" RU("Адаптер") },
	[S_BT_NEARBY]       = { "Devices nearby" RU("Устройства рядом") },
	[S_BT_IDLE]         = { "Auto disconnect" RU("Автоотключение") },
	[S_BT_IDLE_FMT]     = { "%d min" RU("%d мин") },
	[S_NEVER]           = { "Never" RU("Никогда") },
	[S_BT_PAIR]         = { "Pair" RU("Сопрячь") },
	[S_BT_CONNECT]      = { "Connect" RU("Подключить") },
	[S_BT_DISCONNECT]   = { "Disconnect" RU("Отключить") },
	[S_BT_FORGET_AGAIN_FMT] = { "X again: forget %s" RU("X ещё раз: забыть %s") },
	[S_BT_TYPE_FMT]     = { "Type this code on %s, then press Enter:"
				RU("Наберите этот код на %s и нажмите Enter:") },
	[S_BT_CONFIRM_FMT]  = { "Does %s show this code?" RU("%s показывает этот код?") },
	[S_BT_TYPED_FMT]    = { "typed %d of %d" RU("набрано %d из %d") },
	[S_BT_YES]          = { "Yes" RU("Да") },
	[S_BT_NO]           = { "No" RU("Нет") },
	[S_MEMCAL]          = { "Memory calibration" RU("Калибровка памяти") },
	[S_MC_CORRECTIONS]  = { "Memory lines corrected" RU("Исправлено линий памяти") },
	[S_MC_NONE]         = { "none" RU("нет") },
	[S_MC_LINES_ONE_FMT]  = { "%d line" RU("%d линия") },
	[S_MC_LINES_FEW_FMT]  = { "%d lines" RU("%d линии") },
	[S_MC_LINES_MANY_FMT] = { "%d lines" RU("%d линий") },
	[S_MC_NOT_USED]     = { "Saved corrections work after the next restart."
				RU("Сохранённые исправления заработают после перезагрузки.") },
	[S_MC_INTERRUPTED_THIS_FMT] = { "The last calibration was interrupted. Parts done: %d of 8."
					RU("Прошлая калибровка прервалась. Готово частей: %d из 8.") },
	[S_MC_INTERRUPTED_BEFORE_FMT] = { "The device restarted during the last calibration. Parts done: %d of 8."
					  RU("Во время прошлой калибровки приставка перезагрузилась. Готово частей: "
					     "%d из 8.") },
	[S_MC_RUNNING_ELSEWHERE] = { "A calibration is running in the background. Wait until it ends."
				     RU("Калибровка уже идёт в фоне. Дождитесь её конца.") },
	[S_MC_START]        = { "Start the calibration" RU("Начать калибровку") },
	[S_MC_RESUME]       = { "Continue the calibration" RU("Продолжить калибровку") },
	[S_MC_START_ASK]    = { "The calibration takes about 8 minutes: leave the device alone meanwhile. It "
				"checks the memory at its limits, so the device may restart by itself; then "
				"open this screen again and the calibration goes on. Start?"
				RU("Калибровка займёт около 8 минут, всё это время не трогайте приставку. Она "
				   "проверяет память на пределе, поэтому приставка может сама перезагрузиться. "
				   "Тогда откройте этот экран снова, и калибровка продолжится. Начать?") },
	[S_MC_GAME_FMT]     = { "%s is minimised: the calibration needs the device to itself. Close the game "
				"and start?"
				RU("Игра «%s» свёрнута, а калибровке нужна вся приставка. Закрыть игру и "
				   "начать?") },
	[S_MC_OTHER_MINIMISED] = { "A program is minimised: the calibration needs the device to itself. Close it "
				   "and start?"
				   RU("Свёрнута программа, а калибровке нужна вся приставка. Закрыть её и "
				      "начать?") },
	[S_MC_CLEAR]        = { "Remove the corrections" RU("Убрать исправления") },
	[S_MC_CLEAR_ASK]    = { "Remove the memory corrections? From the next start the memory works as the "
				"device sets it up."
				RU("Убрать исправления памяти? Со следующего включения память будет работать так, "
				   "как её настраивает приставка.") },
	[S_MC_CLEARED]      = { "Removed. The memory works without corrections after the next restart."
				RU("Убраны. Без исправлений память заработает после перезагрузки.") },
	[S_MC_RUNNING_FMT]  = { "Checking the memory: %d%%" RU("Проверка памяти: %d%%") },
	[S_MC_LEFT_FMT]     = { "About %d min left" RU("Осталось около %d мин") },
	[S_MC_HINT_START]   = { "Games crash under load? Run it: about 8 minutes"
				RU("Игры вылетают под нагрузкой? Калибровка: около 8 минут") },
	[S_MC_HINT_CLEAR]   = { "The corrections kept go, from the next start"
				RU("Исправления удалятся со следующего включения") },
	[S_MC_HINT_RUNNING] = { "Do not touch or turn it off; restarted: open this again"
				RU("Не трогайте и не выключайте; после сбоя откройте снова") },
	/* the boot loader applies them (ddr-tune): from the restart this row does */
	[S_MC_HINT_SAVE_RESTART] = { "The corrections work from the restart it makes"
				     RU("Исправления заработают после этой перезагрузки") },
	[S_MC_HINT_SAVE]    = { "The corrections work from the next start" RU("Исправления заработают при следующем включении") },
	[S_MC_HINT_DISCARD] = { "What was found is forgotten, all stays as it was"
				RU("Найденное забудется, всё останется как было") },
	[S_MC_HINT_RESTART] = { "The corrections work after the restart" RU("Исправления заработают после перезагрузки") },
	[S_MC_STOP]         = { "Stop the calibration" RU("Остановить калибровку") },
	[S_MC_DONE_NONE]    = { "No memory errors: nothing to correct."
				RU("Ошибок памяти нет: исправлять нечего.") },
	[S_MC_DONE_CLEARS_FMT] = { "The corrections saved before (%s) are no longer needed: Save removes them."
				   RU("Исправления, сохранённые раньше (%s), больше не нужны: «Сохранить» "
				      "их уберёт.") },
	[S_MC_DONE_FMT]     = { "Errors found: %s of the memory (bits %s). Save corrects them."
				RU("Найдены ошибки: %s памяти (биты %s). «Сохранить» их исправит.") },
	[S_MC_DONE_ONE_FMT] = { "An error found: %s of the memory (bit %s). Save corrects it."
				RU("Найдена ошибка: %s памяти (бит %s). «Сохранить» её исправит.") },
	[S_MC_SAVE_RESTART] = { "Save and restart" RU("Сохранить и перезагрузить") },
	[S_MC_SAVE]         = { "Save" RU("Сохранить") },
	[S_MC_DISCARD]      = { "Do not save" RU("Не сохранять") },
	[S_MC_SAVED]        = { "Saved. The corrections work after the next restart."
				RU("Сохранено. Исправления заработают после перезагрузки.") },
	[S_MC_SAVED_NONE]   = { "Saved: no corrections are kept."
				RU("Сохранено: исправлений нет.") },
	[S_MC_STOPPED]      = { "The calibration was stopped. Nothing was changed."
				RU("Калибровка остановлена. Ничего не изменилось.") },
	[S_MC_FAILED_FMT]   = { "The calibration did not finish: %s." RU("Калибровка не закончилась: %s.") },
	[S_MC_WHY_TRAINED]  = { "the memory reads wrong even as the device set it up"
				RU("память ошибается даже без исправлений") },
	[S_MC_WHY_LOWERING] = { "the memory read wrong while its settings were put back; start it again"
				RU("память ошиблась, пока возвращались её настройки; запустите калибровку "
				   "ещё раз") },
	[S_MC_WHY_KILLED]   = { "its program was ended" RU("её программа была завершена") },
	[S_MC_WHY_BUSY]     = { "another calibration is running" RU("уже идёт другая калибровка") },
	[S_MC_WHY_SAVE]     = { "the corrections could not be saved" RU("не удалось сохранить исправления") },
	[S_MC_WHY_OTHER]    = { "an error" RU("ошибка") },
	[S_MC_GAME_BLOCKED] = { "The memory calibration is running: games start once it has ended."
				RU("Идёт калибровка памяти: игры запустятся после её конца.") },
	[S_GAME_RESTORING]  = { "Its saved games are being restored: start it once that has ended."
				RU("Идёт восстановление сохранений этой игры: запустите её, когда оно закончится.") },
	[S_GAME_DELETING]   = { "The site is deleting this game from the card."
				RU("Сайт приставки удаляет эту игру с карты.") },
	[S_GROUP_CONNECTED] = { "Connected" RU("Подключено") },
	[S_GROUP_SAVED]     = { "Saved" RU("Сохранённые") },
	[S_GROUP_AVAILABLE] = { "Available" RU("Доступные") },
	[S_BT_GROUP_PAIRED] = { "Paired" RU("Сопряжённые") },
	[S_STATE_CONNECTED] = { "Connected" RU("Подключено") },
	[S_STATE_CONNECTING] = { "Connecting\xe2\x80\xa6" RU("Подключение\xe2\x80\xa6") },
	[S_STATE_GETTING_IP] = { "Getting an address\xe2\x80\xa6" RU("Получение адреса\xe2\x80\xa6") },
	[S_STATE_SAVED]     = { "Saved" RU("Сохранена") },
	[S_STATE_WRONG_KEY] = { "Wrong key" RU("Неверный ключ") },
	[S_STATE_PAIRED]    = { "Paired" RU("Сопряжено") },
	[S_STATE_PAIRING]   = { "Pairing\xe2\x80\xa6" RU("Сопряжение\xe2\x80\xa6") },
	[S_STATE_DISCONNECTING] = { "Disconnecting\xe2\x80\xa6" RU("Отключение\xe2\x80\xa6") },
	[S_WIFI_EMPTY_SEARCHING] = { "Looking for networks\xe2\x80\xa6" RU("Поиск сетей\xe2\x80\xa6") },
	[S_WIFI_EMPTY_OFF]  = { "Wi-Fi is off" RU("Wi-Fi выключен") },
	[S_WIFI_EMPTY_NONE] = { "Wi-Fi is not available" RU("Wi-Fi недоступен") },
	[S_WIFI_EMPTY_NONE_WHY] = { "No adapter, or wpa_supplicant is not running"
				    RU("Нет адаптера или не запущен wpa_supplicant") },
	[S_BT_EMPTY_SEARCHING] = { "Looking for devices\xe2\x80\xa6" RU("Поиск устройств\xe2\x80\xa6") },
	[S_BT_EMPTY_OFF]    = { "Bluetooth is off" RU("Bluetooth выключен") },
	[S_BT_EMPTY_NONE]   = { "Plug a Bluetooth adapter in" RU("Вставьте адаптер Bluetooth") },
	[S_BT_EMPTY_NONE_WHY] = { "into the USB port" RU("в порт USB") },
	[S_WIFI_HINT_SWITCH] = { "Networks are looked for while this screen is open"
				 RU("Сети ищутся, пока открыт этот экран") },
	[S_WIFI_HINT_KEY]   = { "Needs the network's key" RU("Нужен ключ сети") },
	[S_WIFI_HINT_OPEN]  = { "An open network: no key" RU("Открытая сеть, без ключа") },
	[S_HINT_FORGET]     = { "Forget: X twice" RU("Забыть: X дважды") },
	[S_HINT_CONNECTED]  = { "Connected now" RU("Подключено сейчас") },
	[S_BT_HINT_SWITCH]  = { "Not in the list? Put it into pairing mode"
				RU("Нет в списке? Включите на нём сопряжение") },
	[S_BT_HINT_PAD]     = { "Pad: hold its pairing button until the light blinks"
				RU("Геймпад: держите кнопку сопряжения, пока мигает") },
	[S_BT_HINT_AUDIO]   = { "Headphones: hold the power button until it blinks"
				RU("Наушники: держите кнопку питания, пока мигает") },
	[S_BT_HINT_OTHER]   = { "Put the device into pairing mode" RU("Включите на устройстве режим сопряжения") },
	[S_STATE_NO_ADAPTER] = { "No adapter" RU("Нет адаптера") },
	[S_STATE_NOT_CONNECTED] = { "Not connected" RU("Не подключено") },
	[S_UPD_LAST_FAILED_WHY] = { "Back to the version before it" RU("Приставка вернулась к прежней версии") },
	[S_KB_PAGE]         = { "Layout" RU("Раскладка") },
	[S_WIFI_KEY_TITLE_FMT] = { "Key of %s" RU("Ключ сети %s") },
	[S_PAD_MINIMISE]    = { "minimise" RU("свернуть") },
	[S_PAD_QUICK]       = { "quick menu" RU("быстрое меню") },
	[S_PAD_VOLUME]      = { "volume" RU("громкость") },
	[S_CTL_DPAD_UP]     = { "D-pad up" RU("Крестовина вверх") },
	[S_CTL_DPAD_DOWN]   = { "D-pad down" RU("Крестовина вниз") },
	[S_CTL_DPAD_LEFT]   = { "D-pad left" RU("Крестовина влево") },
	[S_CTL_DPAD_RIGHT]  = { "D-pad right" RU("Крестовина вправо") },
	[S_CTL_DPAD]        = { "D-pad" RU("Крестовина") },
	[S_CTL_KEPT_FMT]    = { "kept by the console: %s" RU("держит приставка: %s") },
	[S_CTL_NOTHING]     = { "does nothing" RU("ничего не делает") },
	[S_CTL_NO_LABEL]    = { "no action labelled" RU("действие не подписано") },
	[S_CTL_NOT_ON_PAD]  = { "this pad has none" RU("на этом геймпаде нет") },
	[S_CTL_LSTICK_GROUP] = { "Left stick" RU("Левый стик") },
	[S_CTL_RSTICK_GROUP] = { "Right stick" RU("Правый стик") },
	[S_CTL_GYRO_GROUP]  = { "Gyro" RU("Гироскоп") },
	[S_CTL_X_INVERTED]  = { "X inverted" RU("X наоборот") },
	[S_CTL_Y_INVERTED]  = { "Y inverted" RU("Y наоборот") },
	[S_CTL_SPEED]       = { "Speed" RU("Скорость") },
	[S_CTL_AIM]         = { "Aiming" RU("Прицел") },
	[S_GAMES_CARD]      = { "Games card" RU("Карта игр") },
	[S_GAMES_MEMORY]    = { "Device's memory" RU("Память приставки") },
	[S_GAMES_CARD_SHORT]   = { "Card" RU("Карта") },
	[S_GAMES_MEMORY_SHORT] = { "Memory" RU("Память") },
	[S_GAMES_SPACE_FMT] = { "%s free of %s" RU("свободно %s из %s") },
	[S_GAMES_HINT]      = { "A: the game's data, deleting it" RU("A — данные игры и удаление") },
	[S_GAMES_NONE]      = { "No games on the card" RU("Игр на карте нет") },
	[S_GAMES_AWAY_DETAIL] = { "The list comes back once the disk is disconnected"
				  RU("Список вернётся, когда диск отключат от компьютера") },
	[S_GAMES_NO_FILES_HINT] = { "No folder of its own: saves only" RU("Своей папки нет: только сохранения") },
	[S_OPT_DEL_RUNNING_FMT] = { "\"%s\" is running (minimised). Close it first: X on its tile on the home "
				    "screen; then delete."
				    RU("Игра «%s» запущена (свёрнута). Сначала закройте её: X на её плитке на "
				       "главном экране, — затем удаляйте.") },
	[S_OPT_GAME_GONE_FMT] = { "\"%s\" is no longer on the card" RU("Игры «%s» больше нет на карте") },
	[S_OPT_DEL_PART_FMT] = { "\"%s\" was not deleted wholly: %s (%s). What is left of it stays on the "
				 "card: delete it again."
				 RU("Игра «%s» удалена не полностью: %s (%s). Оставшиеся файлы — на карте: удалите "
				    "игру ещё раз.") },
	[S_OPT_DATA_PART_FMT] = { "The saves of \"%s\" were not deleted wholly: %s (%s). Delete them again."
				  RU("Сохранения игры «%s» удалены не полностью: %s (%s). Удалите их ещё раз.") },
	[S_NOTE_DISCONNECTED] = { "Disconnected" RU("Отключено") },
	[S_NOTE_IDLE_OFF]   = { "Disconnected: idle" RU("Отключено: бездействие") },
	[S_NOTE_NO_ANSWER]  = { "No answer: is it in pairing mode?" RU("Нет ответа: оно в режиме сопряжения?") },
	[S_NOTE_REFUSED]    = { "Pairing refused" RU("Сопряжение отклонено") },
	[S_NOTE_PAIR_FAILED] = { "Could not pair" RU("Не удалось сопрячь") },
	[S_NOTE_CONNECT_FAILED] = { "Could not connect" RU("Не удалось подключить") },
};

static int lang = LANG_EN;

int i18n_set(const char *name)
{
	int i;

	for (i = 0; i < LANG_COUNT; i++)
		if (name && !strcmp(name, names[i])) {
			lang = i;
			return 0;
		}
	return -1;
}

const char *i18n_lang(void)
{
	return names[lang];
}

int i18n_count(void)
{
	return LANG_COUNT;
}

const char *i18n_next(const char *code)
{
	int i;

	for (i = 0; i < LANG_COUNT; i++)
		if (code && !strcmp(code, names[i]))
			return names[(i + 1) % LANG_COUNT];
	return names[0];
}

const char *tr(enum str_id id)
{
	if (id < 0 || id >= S_COUNT)
		return "?";
	return strings[id][lang] ? strings[id][lang] : strings[id][LANG_EN];
}
