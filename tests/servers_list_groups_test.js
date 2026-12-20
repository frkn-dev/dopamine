// Contract test for the server-list group builder (client/ui/qml/Components/ServersListView.qml).
//
// Why it exists: 4.8.14.236 kept a hand-added config in the model (the previous
// fix) and the server list then came up EMPTY for anyone who had imported one —
// only the static "Auto-select" button was left. Cause: `rebuildGroups()` read
// `i` — a loop counter from an unrelated `for (let i = …)` above — in the v1
// branch of the group key, which only runs for rows WITHOUT a subscription (a
// hand-added .conf, a share link). That threw `ReferenceError: i is not
// defined`, the exception aborted the rebuild before `groupsModel` was filled,
// and the list drew nothing at all. With no imported row the branch is never
// taken, which is why it looked fine in every test that had a subscription only.
//
// The test is not a copy of the builder: it splices the real `function` blocks
// out of the .qml at run time, so a change to the builder either keeps these
// assertions green or breaks them here.
//
// Run (needs node, no Qt):
//   node tests/servers_list_groups_test.js
//
// Exit code 0 = every scenario passed.

const fs = require('fs');
const path = require('path');

const QML = path.join(__dirname, '..', 'client', 'ui', 'qml', 'Components', 'ServersListView.qml');

const WANTED = ['splitPoolBadge', 'poolKindLabel', 'peerPoolKeyOf', 'protocolRank',
    'protocolKeyOf', 'canonicalProtocolKey', 'pooledProtocolsBySubscription',
    'isShadowedByPool', 'applyVariantTitles', 'variantMatches', 'rebuildGroups'];

const SUB = '4d445627-9542-4a84-8b2e-9eadce22a38c';

// --- pull the real functions out of the QML -------------------------------
function extractFunctions(text, names) {
    const found = {};
    for (const name of names) {
        const head = new RegExp('\\n[ \\t]*function\\s+' + name + '\\s*\\(([^)]*)\\)\\s*\\{');
        const m = head.exec(text);
        if (!m) throw new Error('function ' + name + '() not found in ServersListView.qml');
        let j = m.index + m[0].length - 1;
        let depth = 0;
        for (; j < text.length; ++j) {
            if (text[j] === '{') depth += 1;
            else if (text[j] === '}') {
                depth -= 1;
                if (depth === 0) break;
            }
        }
        // `function name(` -> `root.name = function(` so it hangs off the root object
        found[name] = text.slice(m.index, j + 1)
            .replace(new RegExp('function\\s+' + name + '\\s*\\('), 'root.' + name + ' = function(');
    }
    return found;
}

// --- fixtures: exactly what ServersModel::getServerDisplayData returns ----
function v2Card(sourceIndex) {
    return {
        sourceIndex, name: 'Netherlands', groupName: 'Netherlands', pool: 'eu',
        subscriptionId: SUB, connectionUuid: '', protocol: 'awg', protocolRaw: 'awg',
        env: '0001', countryCode: 'NL', countryName: 'Netherlands', healthLatency: 0,
        healthPing: false, isServerFromGatewayApi: true, isPeerPool: true,
        peerCardId: '0001:eu:amnezia_peer', peerSubscriptionId: SUB, poolKey: 'eu:nl',
        peerVariants: [{ cardId: '0001:eu:amnezia_peer', proto: 'awg', protocol: 'awg' }],
        peerProtocols: ['awg'], serverDescription: 'Netherlands',
    };
}

// A hand-added WireGuard config: no displayInfo, no apiConfig, no peerCardId,
// no subscription — the shape that took the broken branch.
function manualImport(sourceIndex, name) {
    return {
        sourceIndex, name, groupName: name, pool: '',
        subscriptionId: '', connectionUuid: '', protocol: 'wireguard', protocolRaw: 'wireguard',
        env: '', countryCode: '', countryName: '', healthLatency: 0, healthPing: false,
        isServerFromGatewayApi: false, isPeerPool: false, peerCardId: '',
        peerSubscriptionId: '', poolKey: '', peerVariants: [], peerProtocols: [],
        serverDescription: name,
    };
}

// --- one rebuild, with the QML component's own scope ---------------------
function rebuild(rows, subscriptions) {
    const src = fs.readFileSync(QML, 'utf8');
    const fns = extractFunctions(src, WANTED);

    const titles = [];
    const groupsModel = {
        clear() { titles.length = 0; },
        append(g) { titles.push(g.title); },
    };

    // Everything the component root provides, then the real function bodies.
    const declarations = WANTED.map((n) => fns[n]).join('\n');
    const aliases = WANTED.map((n) => 'const ' + n + ' = root.' + n + ';').join('\n');
    const body = `
        ${declarations}
        ${aliases}
        root.expandedGroups = {};
        root.groupVariantsByKey = {};
        root.selectedIndex = 0;
        root.subscriptionFilter = '';
        root.otherSubscriptionValue = '__other__';
        root.rebuildGroups();
    `;

    const model = {
        getServersCount: () => rows.length,
        getServerDisplayData: (i) => rows[i],
        availableSubscriptions: subscriptions,
    };

    // eslint-disable-next-line no-new-func
    new Function('root', 'groupsModel', 'qsTr', 'ServersModel', body)(
        {}, groupsModel, (s) => s, model);
    return titles;
}

let failures = 0;
function scenario(label, rows, subscriptions, expected) {
    let titles;
    try {
        titles = rebuild(rows, subscriptions);
    } catch (e) {
        failures += 1;
        console.log('not ok ' + label + ': THREW ' + e.constructor.name + ' — ' + e.message);
        return;
    }
    const got = JSON.stringify(titles);
    const want = JSON.stringify(expected);
    if (got !== want) {
        failures += 1;
        console.log('not ok ' + label + ': got ' + got + ', expected ' + want);
    } else {
        console.log('ok   ' + label + ' => ' + got);
    }
}

// (a) THE regression: an import next to a subscription must not blow up the
//     rebuild, and must not take the subscription's own row with it.
scenario('import + v2 card', [v2Card(0), manualImport(1, 'my-wg')], [SUB],
    ['Netherlands', 'my-wg']);

// (b) The reported order: the import is added first, while the subscription's
//     cards are still loading, so it sits at index 0.
scenario('import first, v2 card second', [manualImport(0, 'my-wg'), v2Card(1)], [SUB],
    ['Netherlands', 'my-wg']);

// (c) Import with no subscription at all — the broken branch runs alone.
scenario('import only', [manualImport(0, 'my-wg')], [], ['my-wg']);

// (d) Two imports stay two rows instead of merging into one group.
scenario('two imports + v2 card',
    [v2Card(0), manualImport(1, 'my-wg'), manualImport(2, 'my-wg-2')], [SUB],
    ['Netherlands', 'my-wg', 'my-wg-2']);

// (e) Subscription-only stays exactly as before (the path that always worked).
scenario('v2 card only', [v2Card(0)], [SUB], ['Netherlands']);

// (f) An import that reuses the subscription's connectionUuid is still its own
//     group: the key is per-row, not per-uuid.
scenario('import reusing a uuid',
    [v2Card(0), Object.assign(manualImport(1, 'my-wg'), { connectionUuid: 'same' })],
    [SUB], ['Netherlands', 'my-wg']);

// (g) Order must not depend on insertion: the subscription row sorts first
//     because it is a pool, the import lands after it.
scenario('import in the middle', [v2Card(0), manualImport(1, 'my-wg'), v2Card(2)], [SUB],
    ['Netherlands', 'my-wg']);

console.log('\n' + (failures === 0 ? 'PASS' : 'not ok') + ' (' + failures +
    ' failure' + (failures === 1 ? '' : 's') + ')');
process.exit(failures === 0 ? 0 : 1);
