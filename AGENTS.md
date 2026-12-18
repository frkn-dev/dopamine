# Dopamine by FRKN — AGENTS.md

## Прод api: только чтение, всё остальное — по разрешению

`darkmachine2.frkn.org` (`91.199.137.92`, из агентских сессий обычно через `frkn-api-jump`)
— это **живой прод `api.frkn.org`**. Любая работа на этой машине, кроме read-only,
**запрещена**, пока в текущей беседе не получено явное «да» на конкретное действие.

- **Можно:** читать файлы, конфиги и логи; `systemctl status`, `docker ps`, `psql` с `SELECT`;
  `curl` к API; `git status/log/diff`.
- **Нельзя без явного «да»:** сборка (`cargo build`, `cmake`, `make`), тесты, `apt`/`pip`/установки,
  правки любых файлов, `rsync`/`scp` в эту сторону, рестарты и перезапуски сервисов,
  миграции и вообще любые записи в БД, деплой, эксперименты.
- **Билдить на этой машине нельзя вообще** — даже «быстро проверить, компилируется ли».
  Билд-хосты: `build01` (`root@45.9.13.213`).
- **Сомневаешься, read-only это или нет — считай, что нет**, и спроси.

Общее правило по всем машинам и репозиториям: **любая работа, кроме read-only, требует
авторизации** — явного «да» владельца в текущей беседе на это конкретное действие.
Согласие на просмотр не является согласием на изменение. Выкатка, рестарты и удаление
чего-либо на серверах — всегда после отдельного «ок».


VPN-клиент (форк AmneziaVPN): Qt6/QML, C++20. Платформы: macOS (arm64/intel), iOS, Android, Windows.
Протоколы: AmneziaWG (основной, v3.1+ с I1–I5/junk-пакетами), Xray/VLESS. OpenVPN и SSH-серверы выпилены — не воскрешать без явного запроса.

## С чего начать

1. `HUMANS.md` — что делаем сейчас и что застряло.
2. Этот файл — как работаем.
3. Дальше только то, что нужно задаче: `frkn-docs/` (API: подписки, share-токены, devices, IAP), `deploy/BUILD_RELEASE.md` (релизный процесс). Не читать всё подряд.

Версию не угадывать: единственный источник — `set(DOPAMINE_VERSION ...)` в `CMakeLists.txt`.

## WORKING.md — замок между агент-сессиями

В корне есть `WORKING.md`: кто из агентов что делает прямо сейчас. В репозитории
часто работают несколько сессий одновременно, и без этого файла они перебивают
друг друга — один коммитит чужой WIP, второй откатывает прод.

- **Перед задачей** — прочитай `WORKING.md`. Нужные файлы/ветка заняты → не начинай, скажи юзеру.
- **Перед первым изменением** — запиши себя в «Активные»: кто, время МСК, ветка, файлы, что делаешь.
- **Закончил** — перенеси блок в «История» с хешем коммита.
- Чужой блок не трогай. Деплой — отдельный блок `ЭКСКЛЮЗИВ`.
- Собирай из своего worktree, не из общего дерева.

## HUMANS.md — статус работы

В корне репозитория есть `HUMANS.md` — человекочитаемый статус: ветка, текущая задача, что сделано, что дальше, блокеры.

- В начале задачи обнови `Current`: ветка, задача, статус, дата.
- В конце задачи добавь пункт в `Done` (дата, короткое описание, commit hash если есть) и обнови `Next`.
- `Done` держи коротким: последние 5–10 пунктов; полная история — в git.
- `HUMANS.md` — это «что делаем сейчас», `AGENTS.md` — «как работаем». Не дублируй правила.
- Не пиши секреты: токены, пароли, приватные ключи.
- Для кросс-репо задач используй одинаковый короткий Task ID и ссылки на другие `HUMANS.md`.
- Если задача заблокирована — зафиксируй это в `Blockers / Notes`, а не только в чате.

## Навигация по репо

- `client/` — приложение (QML UI в `client/ui/`, платформенный код в `client/platforms/`, демон в `client/daemon/`)
- `service/` — системный сервис (Windows/macOS privileged helper)
- `ipc/` — IPC между приложением и сервисом (.rep, Qt RemoteObjects)
- `deploy/` — билд-скрипты всех платформ + `BUILD_RELEASE.md` (релизный процесс, схема версий)
- `client/3rd-prebuilt/` — пребилды (tunnel.dll и пр.) — в гите, не пересобирать без необходимости
- `client/translations/` — локализация, см. раздел ниже
- `frkn-docs/` — внутренняя документация по API и протоколам (актуальное); `docs/` — легаси-диаграммы OpenVPN, не читать для текущих задач

## Локализация

- Языки: **только en / ru / uk**. Референс — английский, от него обновлять ru и uk.
- Слоган «Privacy is our Religion» **не переводится** ни на один язык.
- Протокол «AmneziaWG» в названиях остаётся как есть; остальные упоминания Amnezia из UI вычищены — не возвращать.

## Версионирование

Схема **major.minor.patch.tweak** (например 4.8.14.54):
- Apple marketing version = первые 3 компонента (4.8.14), CFBundleVersion = tweak (54)
- Windows MSI = major.minor.tweak (4.8.54)
- Android versionName = полная версия, versionCode растёт монотонно всегда
- **После бампа версии iOS-сборка через Xcode требует реконфигура cmake**, иначе версия зашита старая
- **После добавления/удаления cpp/h-файлов тоже нужен реконфиг cmake в каждом билд-дереве** — сорцы собираются `file(GLOB_RECURSE)`, без реконфига будут undefined symbols на новых классах
- Подробно: `deploy/BUILD_RELEASE.md`

## Билды

Рецепт ниже проверен на релизе 4.8.14.233 (18.12.2026) — все шесть артефактов и архив iOS
из одного коммита. Подробный процесс релиза и схема версий — `deploy/BUILD_RELEASE.md`.

**Перед любой сборкой**
- `df -h /` — нужно ≥ 5 ГБ свободно. При забитом диске падают все три платформы, а ошибки
  врут (`cmake`/`xcode`/`gradle`). Веса: `deploy/build` ~2 ГБ, `deploy/build-macos-local-*`
  ~0,9 ГБ каждый, `build-ios-upload` ~0,6 ГБ, Android-билд ~2 ГБ.
- Бамп версии — только `set(DOPAMINE_VERSION 4.8.14.NNN)` в корневом `CMakeLists.txt`
  (+ `APP_ANDROID_VERSION_CODE`, растёт всегда). После бампа — **реконфиг каждого билд-дерева**
  (`cmake -S . -B <dir>`), иначе версия зашита старая. После добавления/удаления cpp/h — тоже
  реконфиг (`file(GLOB_RECURSE)`).
- Мак-билды читают рабочее дерево: не править код во время сборки, мак-билды **не параллелить**.
- Релиз собирать из одного коммита: после последнего коммита пересобрать **все** артефакты.
  Проверка — mtime артефакта ≥ `git log -1 --format=%ct`.
- На `darkmachine2` (прод api) не собирать вообще.

**macOS (arm64, затем intel; arm64 ~3 мин, intel с нуля ~10 мин)**
```bash
export PATH=/Users/2pizza/c/6.10.1/6.10.1/macos/bin:$PATH
cmake --build deploy/build-macos-local-arm64 -j8
macdeployqt deploy/build-macos-local-arm64/client/Dopamine.app -always-overwrite -qmldir=client
bash deploy/package_macos_pkg.sh deploy/build-macos-local-arm64 Dopamine-arm64.pkg
# intel: cmake -S . -B deploy/build-macos-local-intel -DMACOS_ARCH=x86_64, дальше то же с Dopamine-intel.pkg
```
Результат: `deploy/build-macos-local-{arm64,intel}/pkg/Dopamine-{arm64,intel}-4.8.14.NNN.pkg`
(подписан, нотаризован, застейплен). Строка `ERROR: no file at "/Applications/Postgres.app/.../libpq.5.dylib"`
от `macdeployqt` — **не ошибка**. `pkg/dopamine_install.pkg` — промежуточный, на сайт идёт файл с версией в имени.

**iOS на телефон (dev-профиль, ~5 мин)**
```bash
export DEVELOPER_DIR=/Applications/Xcode-26.1.1.app/Contents/Developer
cmake -S . -B build-ios-upload
cd build-ios-upload && rm -f client/qrc_resources.cpp && rm -rf client/Release-iphoneos/Dopamine.app
xcodebuild -project Dopamine.xcodeproj -target Dopamine -configuration Release -sdk iphoneos CODE_SIGNING_ALLOWED=NO build
```
- `rm -f client/qrc_resources.cpp` обязателен: xcodebuild не перегенерирует Qt-ресурсы и
  правки QML в сборку не попадут.
- Подпись dev-профилем (app + `PlugIns/FRKNNetworkExtension.appex`): из профиля
  `Team Provisioning` достать `Entitlements` (`security cms -D -i <profile>` → `plutil -extract
  Entitlements xml1 -o`), положить `embedded.mobileprovision` в оба бандла,
  `codesign --force --sign "Apple Development: ..." --entitlements <plist> --timestamp=none
  --generate-entitlement-der <bundle>`.
- Установка / запуск: `xcrun devicectl device install app --device <UDID> <app>`,
  `xcrun devicectl device process launch --terminate-existing [--console] --device <UDID> org.frkn.dopamine`.
  Телефон `0B7AFF04-E912-5EFF-B457-F0EE723AAA8A`. **Заблокированный телефон**: launch падает
  (`RequestDenied`/`Locked`), `--console` печатает 0 строк — разблокировать и повторить.

**iOS → TestFlight (~5 мин + обработка у Apple)**
```bash
xcodebuild -project build-ios-upload/Dopamine.xcodeproj -scheme Dopamine -configuration Release \
  -sdk iphoneos -archivePath build-ios-upload/Dopamine.xcarchive archive \
  -allowProvisioningUpdates CODE_SIGN_STYLE=Automatic CODE_SIGN_IDENTITY="Apple Development" PROVISIONING_PROFILE_SPECIFIER=
xcodebuild -exportArchive -archivePath build-ios-upload/Dopamine.xcarchive \
  -exportPath build-ios-upload/export -exportOptionsPlist build-ios-upload/exportOptionsExport.plist -allowProvisioningUpdates
xcrun altool --upload-app -f build-ios-upload/export/Dopamine.ipa -t ios \
  --apiKey 9Y92B3WCJF --apiIssuer d3135078-58fb-4834-8f6e-b729e970ba87
```
- `exportOptionsExport.plist`: `method=app-store-connect`, `destination=export`, `teamID=455SJ7P6J3`,
  `signingStyle=automatic`, `stripSwiftSymbols=false`, `uploadSymbols=false` (openrsync macOS 15.7
  ломает копирование символов).
- `destination=upload` (и plist из `deploy/`) падают: `Copy failed`, затем `Failed to Use Accounts`.
  Не тратить время — сразу экспорт → `altool` с API-ключом (`AuthKey_9Y92B3WCJF.p8` в корне).
- Проверка: App Store Connect API `GET /v1/builds` (ES256 JWT от того же `.p8`, iss =
  issuer из `deploy/package_macos_pkg.sh`) → `processingState: VALID`.

**Android (~3–15 мин на ABI)**
```bash
export PATH=/opt/homebrew/opt/gnu-getopt/bin:$PATH
export JAVA_HOME=/Users/2pizza/Library/Java/JavaVirtualMachines/jdk-17.0.20.1+1/Contents/Home
export ANDROID_SDK_ROOT=$HOME/Library/Android/sdk ANDROID_HOME=$HOME/Library/Android/sdk
export ANDROID_NDK_ROOT=$HOME/Library/Android/sdk/ndk/26.1.10909125
export QT_HOST_PATH=/Users/2pizza/c/6.10.1/6.10.1/macos
export ANDROID_KEYSTORE_PATH=$HOME/frkn-release-key.jks
export ANDROID_KEYSTORE_KEY_ALIAS=frkn-key
export ANDROID_KEYSTORE_KEY_PASS="$(cat ~/.secrets/android_keystore_pass)"
bash deploy/build_android.sh -a arm64-v8a
bash deploy/build_android.sh -a armeabi-v7a
```
- Без GNU getopt скрипт молча печатает usage; без JDK 17 Gradle 8.10 падает.
- Оба ABI кладут APK в один и тот же `deploy/build/client/android-build/build/outputs/apk/release/FRKN-<abi>-release.apk`:
  **копировать файл сразу после каждой сборки** (второй ABI перегенерит каталог).
- Проверка: `$HOME/Library/Android/sdk/build-tools/36.0.0/aapt2 dump badging <apk> | grep versionName`.
- `~/.gradle/caches` **не чистить частями** (`transforms`, `kotlin-dsl` → битые метаданные,
  `Could not read workspace metadata`). Только целиком: `pkill -f GradleDaemon; rm -rf ~/.gradle/caches`.

**Linux `.bin` (build01, ~10 мин)**
```bash
rsync -a --delete --exclude='.git' --exclude='build-ios*' --exclude='deploy/build*' \
  --exclude='client/3rd' --exclude='*.p8' ./ root@45.9.13.213:/root/build/dopamine/
ssh root@45.9.13.213 'cd /root/build/dopamine && QT_VERSION=6.10.1 QT_BIN_DIR=/opt/Qt/6.10.1/gcc_64/bin bash deploy/build_linux.sh'
```
Результат — `deploy/Dopamine_Linux_Installer.bin` (не в `deploy/build`!). Забрать scp и переименовать
в `Dopamine-4.8.14.NNN-linux-x64.bin`.

**Windows MSI (~18 мин)**
```bash
nc -G 3 -z 10.100.100.119 22          # бокс жив? winbox-lan, HOME-PC; 192.168.1.18 закрыт
BOX=winbox-lan BOX_HOST=10.100.100.119 ~/bin/win_build.sh > /tmp/win_build.log 2>&1
```
Скрипт сам синкает патч из рабочего дерева + untracked, чистит их перед `git apply`, сверяет хэши,
собирает и упаковывает. MSI: `C:\build\dopamine\deploy\build_64\Dopamine-<major.minor.tweak>-win64.msi`
(без 3-го компонента), забрать `scp winbox-lan:"C:/build/dopamine/deploy/build_64/<файл>" .`; не подписан.
`ssh winbox-lan` выводит cp1251/UTF-16 — читать через `iconv` или не парсить вывод. Первичная настройка
свежей винды — `deploy/setup_windows_build.ps1` + §4.0 `BUILD_RELEASE.md`. `tunnel.dll` пересобирать
не нужно (только при смене AWG).

**Переводы — общая ловушка всех платформ**
После правки `.ts` цели `.qm` могут не перегенерироваться (файл уже есть) — в артефакт уедет старый язык.
Перед сборкой удалять:
```bash
rm -f deploy/build/client/*.qm deploy/build/client/qrc_translations.cpp deploy/build/android_abi_builds/*/client/*.qm
rm -f deploy/build-macos-local-*/client/*.qm
```
Проверка: `lconvert -i <qm> -o - | grep "<строка>"`, а в бинарнике `.qm` сжаты zlib — обычный
`grep`/`strings` по экзе/so ничего не найдёт (нужен zlib-скан или проверять `qm` до упаковки).
`lupdate` при каждой сборке добавляет в `.ts` два пустых `<source></source>` (из `qsTr("")` в
`PageSetupWizardConfigSource.qml`) — норма, не коммитить и не «чинить».

**Проверка артефактов перед выкладкой**
- APK — `aapt2 dump badging` → `versionName`; PKG — `pkgutil --expand-full <pkg> /tmp/x` → Info.plist
  `CFBundleVersion`; iOS-архив — `plutil -extract ApplicationProperties.CFBundleVersion raw
  build-ios-upload/Dopamine.xcarchive/Info.plist`; MSI и Linux `.bin` — поиск строки версии по файлу.
- Ошибки прошлых лет (оставить): на винде сирота `cmd.exe` лочит `build.log`; «go.zip doesn't look
  like tar archive» = снести `%TEMP%\amneziawg-windows`.

## Git

- Рабочая ветка: `dev`. Пуш: `GIT_SSH_COMMAND="ssh -i ~/.ssh/id_rsa_gh_2pizza -p 443 -o IdentitiesOnly=yes" git push git@ssh.github.com:frkn-dev/dopamine.git dev`
- Коммитить и пушить только по явному запросу юзера
- Не коммитить: логи, `__pycache__/`, `*.backup*`, сгенерированные хедеры (`Dopamine.h`), артефакты билдов, `*.msi`
- В корне лежат платёжные и подписные артефакты (`AuthKey_*.p8`, `agw_private.pem`, `*.key`, сертификаты) — не коммитить, не печатать в чат, не копировать наружу

## Деплой релиза

Живой сайт — **frkn.app**, а не frkn.org: nginx отдаёт `/opt/frkn.app/dopamine/index.html` как `https://frkn.app/`, а `dopamine/en/index.html` — как `https://frkn.app/en/`. Точные page-URL (`/dopamine/`, `/dopamine/en/`) и `frkn.org/dopamine/*` редиректят туда; файлы по `/dopamine/*.pkg|apk|bin` отдаются из `/opt/frkn.app/dopamine/`.

0. **Страницу собирать от живой, а не от копии в репо.** Опубликованные страницы прошлых релизов
   в git не попадали, и деплой из дерева откатывал сайт на прошлую версию. Сначала
   `curl -sL https://frkn.app/ -o /tmp/live.html` и `https://frkn.app/en/ -o /tmp/live_en.html`,
   бампать версию/ссылки/нотесы в них, писать в `dopamine/index.html` и `dopamine/en/index.html`.
   **Обе** страницы (ru + en) — пропустить en = на английской останется старая версия.
1. Бинарники → `~/c/f/frkn.org/dopamine/` (в гите сайта pkg/apk/bin заигнорены, MSI коммитить не надо)
2. Бамп ссылок и бейджа версии в `dopamine/index.html` и `dopamine/en/index.html`
3. Коммит в `frkn.org` (ветка feature/*, правила мёржа — в `~/c/f/frkn.org/AGENTS.md`)
4. Деплой: `./deploy-app.sh` (весь tree) или точечно, чтобы не выкатить чужие правки:
   `RSYNC_RSH="ssh -i ~/.ssh/ed25519_frkn -o IdentitiesOnly=yes" rsync -av --chmod=F644 dopamine/index.html root@141.133.173.16:/opt/frkn.app/dopamine/`
   (+ `dopamine/en/index.html` → `/opt/frkn.app/dopamine/en/`, новые бинарники → `/opt/frkn.app/dopamine/`)
5. Проверка: `curl -s https://frkn.app/ | grep -o 'v4\.8\.14\.[0-9]*'` (и `/en/`), `curl -sI https://frkn.app/dopamine/<файл>` — 200 и Content-Length = локальному. `/opt/frkn.org` — легаси-копия, frkn.app её не отдаёт.

## Известные грабли (не «чинить» без задачи)

- Пустой IPv6-exclusion `/999999` ломал мак — гард на месте
- При деактивации на маке обязателен stop handshake timer, иначе сироты wireguard-go
- AWG 3.1-параметры (I1–I5, junk) портированы на все платформы — не потерять при обновлении 3rd
- UI-фризы при старте были связаны с синхронными вызовами API — сетевое в фоне
- API таймауты у юзеров: базовый таймаут поднят, запасной эндпойнт обсуждён

## Соседние репозитории

| Репо | Что там | Когда лезть |
|---|---|---|
| `../ffcore` | API/ноды, `/sub/<token>`, конфиги подключений | менять поведение подписки/импорта |
| `../frkn-services` | payment-gw, mrkting, dashboard + релизные скрипты | биллинг, триалы, релизы серверных бинов |
| `../frkn.org` | сайт и витрина, откуда качают клиент | бамп ссылок/версий, деплой бинарников |
| `../env` | конфиги серверов, премиум-инвентарь, кросс-репо индекс | живая инфра, задачи на несколько реп |

## Стиль

- Комментарии в коде и commit-мессаджи — на **английском**; русские комментарии в коде, который правишь, переводи в рамках той же правки; пользовательские доки и HUMANS.md — по-русски
- Минимальные диффы, код в стиле окружения, без преждевременных абстракций
- После изменения поведения — обновить комментарии и эту документацию, если затронуто описанное здесь
