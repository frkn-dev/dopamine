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

### hermes · 4.8.14.237 AAB для Google Play
- время: 21.12 07:10 МСК
- ветка: `dev` (общее дерево), без правок кода
- что: сборка AAB (arm64-v8a + armeabi-v7a) из 4.8.14.237 (versionCode 2210) для заливки в Play (там 4.8.14.59 от 25.09)
- файлы: `deploy/build/**` (билд-дерево), артефакт `deploy/build/client/android-build/build/outputs/bundle/release/FRKN-release.aab`
- закончу: когда AAB собран и передан на заливку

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
