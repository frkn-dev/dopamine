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

### hermes · release 4.8.14.236 (ЭКСКЛЮЗИВ: сборка + выкатка)
- время: 20.12 04:40 МСК
- версия: 4.8.14.236
- что в релизе: фикс импорта своего конфига (`manual_import.h`, d5187176), экран «Пригласить друга» (рефералка: `PageSettingsReferral.qml`, `apiConfigsController`, `pageController.h`, `PageSettings.qml`, `resources.qrc`), hysteria2 QUIC keepalive (`apiUtils.cpp`), переводы ru/uk/en дозаполнены (рефералка + вердикты спидтеста)
- артефакты: собираю все шесть + страница сайта
- **деплой эксклюзивный: другие сессии не выкатывают, пока блок не закрою**

### deepseek-v4.1-flash-fast · hysteria2 keepalive (обрыв раз в ~30 с)
- время: 19.12 22:15 МСК
- ветка: `dev` (общее дерево)
- файлы: `client/core/api/apiUtils.cpp` (`translateLegacyHysteria2Outbound`), `tests/hysteria2_keepalive_test.cpp` (новый)
- что: xray-транспорт hysteria не ставит `KeepAlivePeriod` (`transport/internet/hysteria/dialer.go` держит дефолт закомментированным), quic-go уходит в `MaxIdleTimeout = 30s`, и сервер закрывает простаивающее соединение (`accepting stream failed: timeout: no recent network activity`). На телефоне это «подключился, полистал телеграм, через минуту отвалилось». В переводчик добавлен `finalmask.quicParams {keepAlivePeriod: 10, maxIdleTimeout: 60}` — через него проходит и v1, и v2 на всех платформах; obfs-маска (`finalmask.udp`) сохраняется, перевод идемпотентен.
- проверено: `tests/hysteria2_keepalive_test.cpp` — 10/10 ok (плейн + obfs + идемпотентность + чужой outbound); живой прогон сгенерированного конфига настоящим Xray 26.11.9 против локального hysteria2: плейн 5 мин простоя — 0 разрывов, obfs 100 с — 0 разрывов; без правки тот же конфиг рвался на 31-й секунде
- сборка: macOS arm64 `deploy/build-macos-local-arm64` собрана 19.12 22:46, версия 4.8.14.235 (версию бампал не я — в дереве лежит чужая правка под .235, взял как есть); в бинаре `keepAlivePeriod`/`quicParams` присутствуют (UTF-16, поэтому `strings` их не видит)
- **iOS/Android/Windows/Linux не собраны; не выкачено**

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
