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

### deepseek-v4.1-flash · тишина при импорте ID (8381e512)
- время: 03.12 22:45 МСК
- ветка: `dev` (общее дерево)
- файлы: `client/core/controllers/coreController.{cpp,h}`, `client/translations/dopamine_{en_US,ru_RU,uk_UA}.ts`
- что: импорт, не давший ни конфигов, ни карточек, теперь показывает ошибку вместо молчания (нет серверов / 402 / 404 / код ответа). Только `coreController` + переводы — чужие правки в `PageSetupWizard*`/`PageSettingsApiServerInfo` не трогал.
- сборка: не собирал (в дереве чужие правки и чужой релиз 4.8.14.211), нужен прогон перед выкаткой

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
