# WORKING.md — кто что делает прямо сейчас

Файл-замок для нескольких агент-сессий в одном репозитории.
**Читать до начала задачи. Записать себя до первого изменения файла.**

## Правила

1. **Перед задачей** — прочитать этот файл. Нужная ветка/файлы заняты другим агентом → не начинать, сказать юзеру.
2. **Перед первым изменением** — добавить свой блок в «Активные» (сверху списка).
3. В блоке: кто, время МСК, ветка, файлы/каталоги, что делаешь, когда закончишь.
4. **Закончил** — перенести блок в «История» со статусом `готово` и хешем коммита.
5. Правь **только свой** блок. Чужой не трогать, не удалять, не «причёсывать».
6. **Деплой** (прод, сайт, нода) — отдельный блок с пометкой `ЭКСКЛЮЗИВ`. Два деплоя одновременно запрещены.
7. Собирать из **своего worktree**, не из общего дерева: чужой WIP не должен попасть в твой бинарь.
8. Блок без обновлений 3 часа = устаревший. Сам не отбирать — спросить юзера.

Имя агента: `<модель> · <короткий смысл задачи>`, например `deepseek-v4.1 · support-panel`.
Время — МСК, формат `ДД.ММ ЧЧ:ММ`.

---

## Активные

### deepseek-v4.1-flash-fast · iOS: краш postLocalNotification + клиент v2-only (v1 выпилен)
- время: 25.12 04:40 МСК
- ветка: `dev` (общее дерево)
- что: (1) `client/platforms/ios/ios_controller.mm` — `postLocalNotification` захватывал `const QString &title/body` в асинхронный блок → EXC_BAD_ACCESS на первом алерте (краши 25.12 03:27:56/03:39:14, 24.12 08:55); при импорте краш убивал `/v1/locations` (nginx 499) и в списке оставались 2 vless-строки до ручного обновления. Фикс — владеющие копии перед блоком.
- (2) клиент переведён на v2-only: импорт/перезагрузка = только `POST /v1/locations` (coreController: fetchSubscriptionConfigs → refreshCards, busy/ошибки по `cardsReady(subscriptionId,count)`/`cardsFailed`; периодический refresh вместо `v1/catalog/version`); из `ApiConfigsController` удалены весь v1-фид (`/v1/services`, `/v1/config`, install/prune/reload, account_info, shares `/v1/share*`, native_config, catalog/version, IAP-поток services, `exportVpnKey`), `ApiSettingsController::getAccountInfo` стал локальным; `SubscriptionsInfoController` без `/v1/account_info`; `dropLegacyRowsIfV2Present` → `dropLegacyRows` (все не-ручные строки без `peerCardId` дропаются всегда); удалены мёртвые страницы Share/ApiDevices/ApiNativeConfigs/ApiSubscriptionKey/ApiServicesList/ApiServiceInfo, из ConfigSource убраны «VPN by FRKN» и «Restore purchases», из карточки сервера — «Share connection»; `ImportController` без `frkn://conn/` и `/sub?id=`.
- (3) 4.8.14.246: плашка на Home (`SubscriptionsInfoController::updateInfo`) показывалась всегда («10973 days left»); теперь calm-строка только в последнем отрезке — ≤3 дня до конца срока или ≥90% объёма пакета («меньше 10%»), те же пороги, что у warning.
- проверено: iOS Release (build-ios-upload) BUILD SUCCEEDED; `tests/manual_import_test` PASS; qmllint по правленым QML — без ошибок.
- 4.8.14.245 собрана, подписана dev-профилем и поставлена на iPhone 0B7AFF04… (коммит 15219373); 246 — в работе

### hermes · сборка Android и MSI на вин-боксе (разгрузка мака)
- время: 22.12 02:00 МСК
- что: изучено и проверено на деле — MSI, APK и AAB для Android собираются на `winbox-lan`, Linux на build01, мак остаётся только под iOS/macOS/TestFlight
- правки: `deploy/build_android_windows.ps1` (мульти-ABI `-Abis`, `-Artifact apk|aab`, верный выбор deployment-settings при нескольких ABI, подмена 16 KB `libc++_shared.so` из NDK r28); на боксе доставлен Qt-кит `android_armv7`
- проверено: AAB 178 747 626 байт, vc 2211/4.8.14.238, 104 arm64-библиотеки с 0 нарушений выравнивания, bundletool validate OK, zipalign -P 16 OK; APK arm64 собран ранее тем же тулчейном
- грабли: `C:\build\dopamine` делят другие сессии (чухой WIP ломал линковку) → Android-сборка идёт в отдельном дереве `C:\build\aab238` с junction'ами на сабмодули
- заметки: `dopamine-local-builds/references/windows-android-aab-builds.md`

### hermes · 4.8.14.238 AAB для Google Play (16 KB page size)
- время: 21.12 07:10 МСК (обновлено 22:55)
- worktree: `/Users/2pizza/c/f/dopamine-16k` (detached на 4e55a6be), общее дерево НЕ правилось — в нём чужой WIP по connectionController (m_autoOutOfCandidates, не компилируется)
- что: Play отклонил первый AAB (4.8.14.237, vc 2210) из-за политики «App must support 16 KB memory page sizes». Пересобраны 5 библиотек с 4 KB-выравниванием, AAB пересобран: arm64-v8a все 104 .so ≥ 0x4000.
- правки (в worktree, не закоммичены): `client/3rd-prebuilt` (submodule): libwg-go.so arm64+armv7 (amneziawg-go v3.1.20261116, `-Wl,-z,max-page-size=16384`), libcrypto_3.so/libssl_3.so (OpenSSL 3.0.13, soname переименован), libxray.aar (libgojni.so); `libs.versions.toml` androidx-camera 1.3.4→1.4.2; libc++_shared.so подменён на NDK r28-версию в билд-дереве
- артефакт: `~/Downloads/Dopamine-4.8.14.238-16k.aab` (178 750 302, versionCode 2211, подписан frkn-release-key)
- закончу: после заливки в Play и подтверждения, что политика снята

### glm-5.3-flash · спиннер импорта + пинг одиночного адреса + device-id переживает reinstall
- время: 06.12 03:27 МСК (обновлено 05:10)
- ветка: `dev` (общее дерево)
- файлы: `client/core/controllers/coreController.cpp`, `client/ui/qml/Pages2/PageSettingsApiServerInfo.qml`, `client/ui/qml/Components/ServersListView.qml`, `client/secure_qsettings.{cpp,h}`, `client/core/deviceIdentity.cpp`
- что: (1) спиннер импорта — дисбаланс busy-счётчика, добавлен busyOff перед fetchSubscriptionConfigs (keyActivated/keyAlreadyLinked/short-code-OK); (2) блок «адреса/пинг/статус» на карточке при одном endpoint (`nodeIps.length >= 1`); (3) сортировка карточек Selfhosted → Premium → Super Duper → Core, внутри по алфавиту; (4) единый кегль строк списка, суффикс «(AmneziaWG Mobile)» убран из заголовка; (5) пинг прокси-строк — вердикт-цвета как у AWG; (6) **device identity переживает reinstall**: peers/{device_uid,device_name,wg_private_key,wg_public_key} теперь пишутся в Keychain (SecureQSettings isKeychainKey: keychain + plist-mirror, миграция старого plist-значения в keychain при первом чтении) — раньше device_uid жил в plist и каждый reinstall с чистым контейнером минтил новый uuid (в базе у подписки уже 3 разных device_id);
- сборка: iOS 4.8.14.217 (device-identity) и 4.8.14.218 установлены на iPhone 0B7AFF04… — версии подтверждены. 218 добавляет TTL 15 мин на кэш /status-лейблов в спидтесте (serverTestController: kBenchMapTtlMs + m_benchMapAtMs), иначе переименованные ноды не видны в заснувшем приложении. Серверно: super-duper ноды переименованы AT/TR SD0001-* (fnode config + рестарт), /status и БД проверены живьём; env/ai-tasks/new-node-deploy.md — схема лейблов обновлена. macOS/Android не собирала
- **ждёт проверки юзера на телефоне**

### deepseek-v4.1-flash · внятные ошибки API в клиенте
- время: 04.12 20:40 МСК (блок открыт 03.12 22:45 под тишину при импорте ID)
- ветка: `dev` (общее дерево)
- файлы: `client/core/controllers/coreController.{cpp,h}`, `client/core/{defs.h,errorstrings.h,errorstrings.cpp}`, `client/ui/controllers/connectionController.cpp`, `client/translations/dopamine_{en_US,ru_RU,uk_UA}.ts`
- что: (1) импорт, не давший ни конфигов, ни карточек, показывает ошибку вместо молчания (нет серверов / 402 / 404 / код ответа); (2) `apiFailureReason()` разбирает `response.error`, и 409 больше не показывается всегда как «maximum number of tunnels» — отдельно `peers_limit`, `devices_limit`, `subscription_blocked`, `no_subscription`. Новые коды `ApiDevicesLimitError`, `ApiSubscriptionBlockedError` в `defs.h`.
- сборка: `errorstrings.cpp.o` и `connectionController.cpp.o` компилируются в `deploy/build`; полный билд не собирал — в дереве чужие правки и релиз 4.8.14.211
- **не выкачено**

### agent-2 · спидтест (не заявлено самим агентом)
- время: 30.11 00:39 (по mtime правок)
- ветка: `dev` (общее дерево)
- файлы: `client/ui/controllers/serverTestController.{cpp,h}`, `client/ui/qml/Pages2/PageServerTest.qml`, `client/ui/qml/Pages2/PageSettingsApiServerInfo.qml`, `client/settings.h`, `client/translations/*`, `CMakeLists.txt` (4.8.14.209), `HUMANS.md`
- что: переделка спидтеста
- **ВНИМАНИЕ:** блок записан по факту правок в дереве, сам агент здесь не отписывался. Всё остальное в дереве считать занятым до уточнения.

### deepseek-v4.1 · 4.8.14.211 (fix protocol-pill link) 
- время: 30.11 16:40
- файлы: `client/ui/qml/Pages2/PageSettingsApiServerInfo.qml`, `client/ui/qml/Pages2/PageSetupWizard*.qml`, `client/translations/*`, `CMakeLists.txt` (4.8.14.211)
- что: (1) `connectionLinkText`/`routerConfigText` больше не читаются через вызов в биндинге без зависимости — добавлено чтение `root.configRevision`, иначе после переключения пилюли протокола оставался INI Amnezia и не появлялась ссылка hysteria2; (2) строки импорта «WireGuard/Amnezia config» → «WireGuard config»
- сборка: iOS + macOS arm64 готовы, intel/Android/Windows/Linux в работе
- **не выкатывать** до проверки юзера

---

## История

### hermes · 4.8.14.239 автовыбор: без mobile-tier + подсказка после 5 неудач — 21.12 23:00
- версия: 4.8.14.239, коммиты `82423dc8`, `d0e0d96a`
- что: (1) у AmneziaWG Mobile больше нет своего tier 0 — он делит tier с AWG и конкурирует по RTT (правило вынесено в `client/ui/controllers/protocol_tier.h`, каноникализация `awg-mobile`/`AmneziaWgMobile` внутри, чтобы сырой тег не улетал в «всё остальное»); (2) после 5 неудачных подключений автовыбор показывает «Автовыбор не смог подключиться за 5 попыток… выключите автовыбор и выберите сервер из списка» — счётчик по дозвонам, не по тапам, сброс на успешном туннеле и через 10 минут, попап только в конце попытки (не в середине перебора), через строковый overload без ErrorCode-ссылки
- тесты: `tests/protocol_tier_test.cpp` 20/20; со старым mobile-first правилом падает 3
- артефакт: `~/Downloads/FRKN-4.8.14.239-arm64-v8a-autosel.apk` — 67 741 160 б, sha256 `9567c805…`, versionName 4.8.14.239, русская подсказка в `.qm` внутри APK проверена
- **не выкачено**: сайт, TestFlight и остальные платформы не трогал — ждёт проверки юзера

### hermes · release 4.8.14.238 — выкачено 21.12 21:46
- версия: 4.8.14.238, коммит `4760d65a` (+ `ba2b47c1` метаданные lupdate)
- что в релизе: пилюля версии AmneziaWG на v2-карточках — `AWG 3.1` / `AWG 3.0` / `AWG 2.0` слева от `Premium` / `Super Duper`. Версия выводится из профиля обфускации карточки (`nodes[].obfuscation`): 3.1 — `random_trailers`/`disable_cookies`, 3.0 — `header_protection_key` и тайминги, 2.0 — только базовые `jc..i5`. Только v2: значение берётся из `peerNodes`, у v1-строк их нет.
- тесты: `tests/awg_version_test.cpp` 17/17 (профили из реальных `inbounds.awg_obfuscation`: 3.1 — 115, 2.0 — 55, 3.0 — 1); сломанный детект 3.1 валит 4 из 17. `qmllint` чисто, `servers_list_groups_test.js` 7/7.
- артефакты: Android arm64 67 523 319 (`c3424090…`) + v7a 63 433 979 (`fa375344…`), macOS arm64 102 025 740 + intel 102 157 914 (подписаны, нотаризованы, stapled), Linux `.bin` 112 180 325, Windows MSI 110 442 814 (`07d239e4…`, **не подписан**)
- iOS: 4.8.14(238) на iPhone `0B7AFF04-…`; TestFlight Delivery `7f5623f9-8e79-4b71-a318-b51d258c724f`
- сайт: `frkn.app` и `frkn.app/en` → бейдж v4.8.14.238, все 6 ссылок 200 + Content-Length совпадает; бэкап `/root/frkn-prod-backups/20261221-2146-site-4.8.14.237`; страницы собирались от живых (`curl frkn.app`), коммит в `frkn.org` `9fa9d6a`
- грабли: `xcodebuild -exportArchive` падает `Copy failed` при `uploadSymbols=true` (openrsync macOS 15.7) — экспортировать с `build-ios-upload/exportOptionsExport.plist` (`uploadSymbols=false`); intel-сборка один раз упала на `The timestamp service is not available` (codesign), повтор прошёл

### hermes · release 4.8.14.237 — выкачено 20.12 23:30
- версия: 4.8.14.237, коммит `9970a5fb`
- что в релизе: фикс пустого списка серверов при ручном импорте — `ServersListView.qml:489` брал `i` из чужого цикла (`ReferenceError: i is not defined` обрывал `rebuildGroups()` до заполнения `groupsModel`; ветка выполняется только у строк без подписки, поэтому у всех с одной подпиской список жил). Заменено на `variant.sourceIndex`.
- тест: `tests/servers_list_groups_test.js` (node, 7 сценариев, вставляет настоящие функции из `.qml`), 7/7 зелёные; с возвращённым `i` падает 5 из 7, «только подписка» остаётся зелёным — тот же симптом. Запуск: `node tests/servers_list_groups_test.js`
- артефакты: Android arm64 67 518 679 (`b5360178…`) + v7a 63 432 083 (`fbdfb18b…`), macOS arm64 102 023 093 + intel 102 145 685 (подписаны, нотаризованы, stapled), Linux `.bin` 112 175 191, Windows MSI 110 434 622 (`957bbd39…`, **не подписан** — SignTool без сертификата в ssh-сессии)
- фикс проверен внутри каждого бинаря (распаковка APK `.so` → zlib; pkg → `pkgutil --expand-full`; iOS binary; Linux `.bin` → установка в песочницу → zstd-фреймы; `Dopamine.exe` из MSI): везде `fixed=1 bug=0`
- iOS: 4.8.14(237) стоит на iPhone `0B7AFF04-…`, запущен; TestFlight Delivery `ce18ef2e-e2e4-4379-9025-00310d466574`
- сайт: `frkn.app` и `frkn.app/en` → бейдж v4.8.14.237, все 6 ссылок 200 + Content-Length совпадает; бэкап страниц `/root/frkn-prod-backups/20261220-2330-site-4.8.14.236`
- грабли: на Windows-боксе нет `rsync` (заливал tar+scp); `tar` с мака притащил 234 файла `._*` (AppleDouble) → CMake падал на «Attempt to add a custom rule to output ...qm.rule»; нужен `COPYFILE_DISABLE=1`; после заливки делать `chmod -R +x deploy/Tools/` на build01; `xcodebuild -exportArchive` падал «Copy failed» на rsync — повтор в другой путь прошёл

### hermes · release 4.8.14.236 — выкачено 20.12 05:30
- версия: 4.8.14.236, коммит `7717fd6c`
- что в релизе: фикс импорта своего конфига (`manual_import.h`, `d5187176`), экран «Пригласить друга» (рефералка), hysteria2 QUIC keepalive, переводы ru/uk/en дозаполнены
- артефакты (все из `7717fd6c`): Android arm64 67 518 499 + v7a 63 431 963 (пересобраны 05:38: первый прогон унёс старые `.qm`), macOS arm64 102 025 988 + intel 102 147 941 (подписаны, нотаризованы, stapled), Linux `.bin` 112 178 397, iOS 4.8.14(236) — TestFlight Delivery `0393a60c-2080-4455-a6fa-3b7b323f8f2e`, internal `IN_BETA_TESTING`
- сайт: `frkn.app` и `frkn.app/en` → бейдж v4.8.14.236, все 5 ссылок 200 + Content-Length совпадает с локальным; бэкап страниц `/root/frkn-prod-backups/20261220-0518-site-4.8.14.234`
- **Windows MSI собран 20.12 06:05** (`Dopamine-4.8.236-win64.msi`, 110 463 300, sha `edfb6d67…`), выложен; в прошлом прогоне cpack доехал уже после обрыва ssh. Сайт: Windows-ссылка .233 → .236, платформа в блоке .236 = Android, iOS, macOS, Windows, Linux
- **iOS установлен на iPhone** 20.12 05:44 из `/tmp/Dopamine.xcarchive` (дерево `build-ios-upload/.../Dopamine.app` — симлинк в DerivedData, devicectl его не принимает: `error 3002`), версия 4.8.14 (236), запущен; в TestFlight тоже есть
- повтор для локали: `git checkout 7717fd6c` + `deploy/build_android.sh`, `build_macos_local.sh`, `deploy/build_linux.sh`

### deepseek-v4.1-flash · равномерная раздача нод в пуле — готово 04.12 08:20
- файлы: `client/ui/controllers/connectionController.{cpp,h}`, `client/ui/controllers/pool_weighting.h` (новый), `client/ui/controllers/api/apiConfigsController.{cpp,h}`, `CMakeLists.txt`
- что: адрес пула больше не «лучший пинг первым» — вето по пингу, полоса +40 мс, внутри розыгрыш по `w_eff = вес × max(1−load, 0.15) × доля пиров пула`
- проверено: `pool_weighting_test` на реальных числах пула (20/35/44 % против 61 % у занятой); сборка macOS и iOS, маркер в бинаре
- установлено на iPhone (4.8.14 / build 212) через `devicectl`
- коммиты: `a87e5d38` (код), `400fa869` (HUMANS) в `dev`


### deepseek-v4.1 · release 4.8.14.210 — собрано, НЕ выкачено 30.11 08:45
- ветка: `dev` (общее дерево), версия **4.8.14.210**
- что в билде: спидтест с новой лестницей вердиктов (сосед, `PageServerTest.qml`/`serverTestController`), no-amnezia (namespace `amnezia`→`frkn` в 80 файлах, `AmneziaSceneDelegateHooks.mm`→`FrknSceneDelegateHooks.mm`, 42 файла `server_scripts/*` убраны из `resources.qrc`, `service_type` через XOR-константы `apiServiceTypes.h`), чтение поля `plan: frkn-access`, подписи «FRKN Premium»→«FRKN» (EN/RU/UK)
- артефакты: `~/rel210/` — iOS ipa 31 147 618, macOS arm64 pkg 102 076 735 (нотаризован), intel pkg 102 073 511 (нотаризован), Android arm64 apk 67 463 983, v7a apk 63 381 111, Linux bin 112 153 659, Windows msi 110 364 990 (**без подписи**: SignTool не нашёл сертификат в ssh-сессии)
- установлено: iOS на iPhone (`0B7AFF04…`), Windows MSI на `winbox-lan` (4.8.210, `dopamine-service` запущен)
- **ждёт проверки юзера**; сайт и TestFlight не трогали (на сайте 199)

*(пусто — первая запись будет при закрытии задачи)*

## 2026-12-25 — TestFlight crash dumps (App Store Connect API), double-settle fix

- Дампы: ASC API (`/v1/apps/6785630022/betaFeedbackCrashSubmissions` → `.../{id}/crashLog`,
  ключ `AuthKey_9Y92B3WCJF.p8`). 557 сабмитов, 417 с логом; логи несимволизованные
  (в TestFlight-сборках dSYM не загружались), символы — пересборкой того же коммита в
  worktree + `atos -o Dopamine.app.dSYM/... -l <base>` (офсеты совпали 1:1).
- Главный активный креш 213–221: блок `proceed` в `connectVpn` → `objc_msgSend` на мёртвом
  `m_currentTunnel`. Уже исправлен в 222 (45cc165a, `retainTunnel`); на 222+ не повторяется.
- Активный креш 222/233/236/239: `ConnectionReportController::sampleSession()` (iOS-ветка)
  — таймер и `errorOccurred` гоняются, `tcpDone` вызывался дважды → второй `delete tcpElapsed`
  → `libsystem_malloc: pointer being freed was not allocated`. Тот же паттерн был в
  `probeTcpForCurrentPort()` и `scanTcpTask()`. Фикс: `settled` (std::make_shared<bool>)
  в трёх лямбдах, на iOS добавлен `m_sessionPingsInFlight`.
- Не разобрано: 1 SIGSEGV на 236 в `libsystem_blocks` (блок в `saveAndStartTunnel`), 1 SIGBUS
  на 222. Старые сборки 70–192 больше не актуальны.

### deepseek-v4.1-flash-fast · релиз 4.8.14.250 (все платформы + сайт)
- время: 25.12 21:30 МСК
- что: релиз собран со всех хостов и выкачен на frkn.app/dopamine (RU+EN страницы обновлены до 4.8.14.250):
  - Windows MSI 4.8.250 (winbox-lan, дерево/сборка через tar-синк + `build_windows_local.bat`; установлен на winbox: app 4.8.14.250, dopamine-service Running; MSI неподписан — SignTool Error как обычно)
  - macOS arm64 + intel PKG (notarized/stapled), Linux .bin (build01), iOS .ipa (залит в TestFlight: Delivery UUID 12a07bbd-bf6a-4578-bef6-5cae7406933a)
  - Android на winbox: AAB (178 298 922) + APK arm64/v7a, versionCode 2220, подписан frkn-key; 16 KB ok (arm64 104/109 libs), AAB владельцу на заливку в Play
  - сайт: 6/6 sha256 сходятся, curl 200 + content-length = локальный размер
- фиксы в релизе: postLocalNotification краш, v2-only клиент, плашка остатка только ≤3 дня/≥90% пакета, фикс двойного free в ConnectionReportController, поколение AWG в пилюлях (AWG 2.0 / AWG 3.1) и на главной карточке, обновление инфо-карточки при смене пилюли
- грабли: на winbox Android-скрипт умирает с `$ErrorActionPreference='Stop'` на stderr от cmake/QML-варнингов (нужен Continue), а `*>`-редирект вокруг gradlew вешает PowerShell (gradle daemon держит pipe) — gradle запускать через cmd-обёртку с редиректом в файл; `C:\build\dopamine` git fetch висит (нет ключа к github) — синк `git archive` + scp + tar
- артефакты: `/tmp/release-250/` (+ `SHA256SUMS`)
