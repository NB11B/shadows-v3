import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: root
    visible: true
    width: 1200
    height: 790
    minimumWidth: 860
    minimumHeight: 620
    title: "Shadows v3"
    color: "#171a21"
    Material.theme: Material.Dark
    Material.accent: paletteSource.accent
    Material.primary: "#222632"
    property color accent: paletteSource.accent
    property color muted: "#a6b0c2"
    property color panel: "#1e222c"
    property var bindings: []
    property var spatialRows: []
    property int spatialTotal: 0
    property var universe: []
    property int outputCount: 0
    property var readingCounts: ({})
    property var readingPage: null
    readonly property int mathTotal: Object.values(readingCounts).reduce((a, b) => a + b, 0)
    function pageBy(delta) {
        ask("search", "page:" + JSON.stringify([readingPage.mathOffset + delta, readingPage.mathKey]));
    }
    property int proofCount: 0
    property int generatedCount: 0
    property var generated: archive?.generation || null
    property int requestedClass: -1
    function lookupAddress(view) {
        if (view.lookupKey)
            search(view.lookupKey);
        else if (pathAddress?.word === "")
            search("cell:0,0,0,0");
    }
    property bool committingReplay: false
    property var member: null
    property string totals: ""
    property var classes: null
    property bool composite: !!laneResult && !!laneResult.nested
    readonly property bool continued: composite && laneResult.segments.some(s => !!s.continuation)
    readonly property string branchNote: continued ? (laneResult.domainError || "Principal complex branch · Real catalog domain " + op.domain) : op.domain
    property int requestedLane: 0
    property var graphFlow: flows[selectedFlow] || null
    function selectMember(i) {
        if (!graphFlow || scope.currentIndex !== 4)
            return;
        member = null;
        ask("member", JSON.stringify([graphFlow.arity, i]));
    }
    property int revision: 0
    property int sent: -1
    property int selectedFlow: 0
    property var laneResult: bindings[laneTabs.currentIndex] || null
    property var frameFlows: bindings.map((r, i) => Object.assign({}, r, {
            group: laneLabels[i],
            label: laneLabels[i] + "   " + r.formula
        }))
    property var flows: scope.currentIndex === 4 ? universe : scope.currentIndex === 0 ? frameFlows : scope.currentIndex === 1 ? links.filter(r => r.word !== undefined) : scope.currentIndex === 2 ? spatialRows : results.filter(r => r.word).map(r => Object.assign({}, r, {
            group: r.family || "History",
            label: r.label || r.source
        }))
    property var selectedMap: scope.currentIndex === 4 && member && graphFlow ? Object.assign({}, graphFlow, member) : graphFlow
    property bool lanePending: false
    property bool rebind: false
    function refreshLane(fromPort = false) {
        rebind = fromPort;
        revision++;
        bindings = [];
        if (preview && preview.operator)
            preview = null;
        lanePending = true;
        delay.restart();
    }
    function updateLane() {
        if (!bindings[laneTabs.currentIndex])
            return;
        follow();
        // currentIndexChanged can run before the laneResult binding refreshes.
        let r = bindings[laneTabs.currentIndex];
        targetValue.text = r.display;
        preview = r;
        previewFamily = "";
        selected = r.nodes.length - 1;
        pathAddress = null;
        focusWord = "";
        liveMode = false;
        if (scope.currentIndex === 0)
            selectedFlow = laneTabs.currentIndex;
    }
    function mapScope(i) {
        scope.currentIndex = i;
        selectedFlow = i === 0 ? laneTabs.currentIndex : 0;
        if (i === 1 && !archive)
            selectedFlow = Math.max(0, flows.findIndex(v => v.occurrence === selected));
        if (i === 4) {
            member = null;
            ask("atlas", "");
        }
        if (i === 2 && !spatialRows.length)
            ask("spatial", "0");
        if (i === 0 && !bindings.length)
            refreshLane();
        go(5);
    }
    function chooseFlow(i) {
        selectedFlow = i;
        if (scope.currentIndex === 4)
            selectMember(0);
        if (scope.currentIndex === 0) {
            laneTabs.currentIndex = i;
            updateLane();
        }
    }
    Timer {
        id: delay
        interval: 270
        onTriggered: {
            if (!root.lanePending)
                return;
            if (engineApi.busy) {
                restart();
                return;
            }
            root.sent = root.revision;
            root.lanePending = false;
            if (/\b[xy]\b(?!\s*\()/.test(input.text) && root.rebind) {
                root.requestedLane = laneTabs.currentIndex;
                root.ask("tree", JSON.stringify([input.text, factorialN.value, xPort.text, yPort.text]));
            } else
                root.ask("lanes", JSON.stringify([root.op.operator, xPort.text, yPort.text]));
        }
    }
    property int capture: 0
    property int page: tabs.currentIndex
    property var current: ({})
    property var preview: null
    property var active: preview || current
    property var results: []
    property var archive: null
    property var localLinks: active.ontology || []
    property var links: archive ? archive.matches : localLinks.slice().reverse()
    property string requestedWord: ""
    property string requestedRole: ""
    property var pathAddress: null
    property var graphFocus: archive ? (archive.projections?.length ? Object.assign({}, archive.focus, archive.projections[archive.choice || 0]) : archive.focus) : localLinks[selected] || null
    function changeProjection(i) {
        archive = Object.assign({}, archive, {
            choice: i
        });
    }
    property var proof: graphFocus && graphFocus.node ? graphFocus : null
    property string graphWord: graphFocus && graphFocus.word || ""
    property string viewerWord: page === 5 && selectedMap ? selectedMap.word : page === 4 && !pinned ? graphWord : pathWord
    property var catalog: engineApi.operators
    property var op: catalog[Math.max(0, pick.currentIndex)]
    property var lane: op.lanes[Math.max(0, laneTabs.currentIndex)]
    property int selected: -1
    property var term: active.nodes && selected >= 0 ? active.nodes[selected] : null
    property string message: "Starting exact engine…"
    property string device: ""
    property string queryKind: ""
    property bool failed: false
    property string entity: archive ? archive.entity : active.source || "Calculate an expression"
    property var trail: []
    property bool pinned: false
    property string pinWord: ""
    property bool liveMode: false
    property var live: active.live || ({})
    property var inspectedHistory: page === 4 && archive?.history ? archive.history : live
    property string focusWord: ""
    property string pathWord: pinned ? pinWord : pathAddress?.word === "" ? "" : focusWord || (liveMode ? (live.word || "") : (active.word || ""))
    function viewWord(w) {
        pathAddress = page === 4 && graphFocus?.word === w ? graphFocus : null;
        focusWord = w;
        liveMode = false;
        pinned = false;
        go(3);
    }
    property string previewFamily: ""
    property int binding: 1
    function familyValue(f) {
        let n = f === "u*y + x" ? 5 * binding + 2 : f === "u*x + y" ? 2 * binding + 5 : 7 * binding;
        let a = n, b = 10;
        while (b) {
            let t = a % b;
            a = b;
            b = t;
        }
        return (n / a) + (a === 10 ? "" : "/" + (10 / a));
    }
    property var laneLabels: ["Algebra", "Geometry", "Logarithms", "Fractal / recursion"]
    function go(p) {
        tabs.currentIndex = p;
    }
    function ask(action, arg) {
        if (engineApi.busy)
            return;
        failed = false;
        message = action === "solve" ? "Ranking and replaying candidate histories…" : "Checking " + action + "…";
        engineApi.request(action, arg);
    }
    function evaluate() {
        lanePending = false;
        revision++;
        requestedLane = 0;
        if (/\b[xy]\b(?!\s*\()/.test(input.text)) {
            ask("tree", JSON.stringify([input.text, factorialN.value, xPort.text, yPort.text]));
        } else
            ask("calculate", input.text);
    }
    function useOperator(name) {
        const i = catalog.findIndex(o => o.operator === name);
        if (i >= 0)
            pick.currentIndex = i;
    }
    function selectNode(i) {
        follow();
        selected = i;
        if (term) {
            useOperator(term.name);
            if (term.inputs && term.inputs.length === 2) {
                xPort.text = term.inputs[0];
                yPort.text = term.inputs[1];
                if (bindings.length && (bindings[0].operator !== term.name || bindings[0].x !== xPort.text || bindings[0].y !== yPort.text))
                    bindings = [];
            }
        }
    }
    function search(q) {
        go(1);
        query.text = root.active.display && q === root.active.value && q.startsWith("≈") ? root.active.display : q;
        ask("search", q);
    }
    function follow() {
        archive = null;
        trail = [];
        entityField.clear();
        if (scope.currentIndex === 1)
            selectedFlow = 0;
    }
    function showArchive(data) {
        trail = trail.concat([archive]);
        data.choice = Math.max(0, (data.projections || []).findIndex(a => a.word === requestedWord && (!requestedRole || a.role === requestedRole)));
        requestedRole = "";
        requestedWord = "";
        archive = data;
        entityField.clear();
        selectedFlow = 0;
    }
    function openLink(id, word = "", role = "") {
        if (id.trim() && !engineApi.busy) {
            requestedWord = word;
            requestedRole = role;
            ask("graph", id.trim());
        }
    }
    function visit(link) {
        if (link.binding || link.occurrence === undefined) {
            openLink(link.entity, link.word);
            return;
        }
        selected = link.occurrence;
        if (scope.currentIndex === 1)
            selectedFlow = Math.max(0, flows.findIndex(v => v.occurrence === selected));
        focusWord = graphWord;
        message = link.label;
        failed = false;
    }
    function back() {
        archive = trail[trail.length - 1];
        trail = trail.slice(0, -1);
        selectedFlow = 0;
        message = entity;
        failed = false;
    }
    function inspect(r) {
        if (r.incidence !== undefined) {
            requestedClass = r.incidence;
            mapScope(4);
            return;
        }
        if (r.binding) {
            go(4);
            openLink(r.entity, r.word, r.role || "");
            return;
        }
        if (r.nested) {
            requestedLane = catalog[0].lanes.findIndex(l => l.lane === r.lane);
            ask("replay", JSON.stringify([r.source, factorialN.value]));
            return;
        }
        if (r.operator) {
            bindings = [];
            if (r.x !== undefined) {
                xPort.text = r.x;
                yPort.text = r.y;
            }
            useOperator(r.operator);
            laneTabs.currentIndex = op.lanes.findIndex(l => l.lane === r.lane);
            go(2);
            refreshLane();
        } else if (r.proof) {
            go(4);
            if (engineApi.hasGraph)
                openLink(r.entity, r.word, r.role || "");
            else
                showArchive({
                    entity: r.entity,
                    focus: r.proof,
                    matches: []
                });
        } else if (r.nodes) {
            preview = r;
            previewFamily = r.family || "";
            selectNode(r.nodes.length - 1);
        } else {
            previewFamily = r.family || "";
            ask("inspect", r.mode ? r.mode + ":" + r.word : r.word);
        }
    }
    function restore() {
        if (!pinned)
            liveMode = false;
        pathAddress = null;
        focusWord = "";
        preview = null;
        previewFamily = "";
        selectNode((current.nodes || []).length - 1);
    }
    Connections {
        target: engineApi
        function onFinished(action, data) {
            const committing = action === "tree" && root.committingReplay;
            if (committing)
                root.committingReplay = false;
            if (data.outputs !== undefined) {
                outputCount = data.outputs;
                readingCounts = data.readingCounts || ({});
                proofCount = data.proofCount;
                generatedCount = data.generatedCount;
            }
            if (action !== "replay" && action !== "receipt" && (data.outputId || data.rows)) {
                universe = [];
                member = null;
                if (page === 5 && scope.currentIndex === 4)
                    Qt.callLater(() => {
                        if (root.page === 5 && scope.currentIndex === 4)
                            root.ask("atlas", "");
                    });
            }
            if ((action === "tree" && rebind && lanePending) || (action === "lanes" || action === "invert") && sent !== revision)
                return;
            if (action === "atlas" && !data.error) {
                universe = data.matches;
                totals = data.nodes.toLocaleString(Qt.locale(), "f", 0) + " nodes · " + data.edges.toLocaleString(Qt.locale(), "f", 0) + " edges" + (root.mathTotal ? " · " + root.mathTotal.toLocaleString(Qt.locale(), "f", 0) + " readings" : "");
                device = data.device;
                selectedFlow = Math.max(0, universe.findIndex(r => r.arity === requestedClass));
                requestedClass = -1;
                message = totals;
                Qt.callLater(() => root.selectMember(0));
                return;
            }
            if ((action === "member" || action === "locate") && !data.error) {
                selectedFlow = universe.findIndex(r => r.arity === data.arity);
                edgeList.currentIndex = 0;
                member = data;
                recordNo.value = data.occurrence + 1;
                edgeList.currentIndex = data.slot || 0;
                message = "Target " + data.entity + "   ·   Block " + data.block;
                return;
            }
            if (action === "spatial" && !data.error) {
                spatialRows = data.matches;
                spatialTotal = data.total;

                selectedFlow = 0;
                message = spatialTotal + " spatial records · full archive";
                return;
            }
            if (data.rows) {
                classes = data.classes || null;
                if (data.classes) {
                    bindings = [];
                    let r = data.rows[requestedLane] || data.rows[0];
                    useOperator(r.operator);
                    laneTabs.currentIndex = r.index;
                    if (action === "replay") {
                        bindings = data.rows;
                        updateLane();
                        device = data.device;
                        message = "Replay preview · Draft preserved · Use result to commit";
                        go(2);
                        return;
                    }
                    current = r;
                    preview = null;
                    bindings = data.rows;
                    updateLane();
                    preview = null;
                    engineApi.saveDraft(input.text);
                    device = data.device;
                    message = "Nested replay · " + r.nodes.length + " occurrences   ·   " + classes.index + "!   ·   classes " + classes.counts.join(" → ");
                    if (page !== 4 && !(page === 5 && scope.currentIndex === 1))
                        go(committing || action === "calculate" ? 0 : 2);
                    return;
                }
                let r = data.rows[0];
                if (action === "calculate") {
                    bindings = [];
                    useOperator(r.operator);
                    xPort.text = r.x;
                    yPort.text = r.y;
                    laneTabs.currentIndex = 0;
                    current = r;
                    restore();
                    engineApi.saveDraft(input.text);
                    if (page !== 4 && !(page === 5 && scope.currentIndex === 1))
                        go(0);
                }
                if (action === "invert") {
                    xPort.text = r.x;
                    yPort.text = r.y;
                }
                bindings = data.rows;
                updateLane();
                if (action === "calculate")
                    preview = null;
                device = data.device;
                message = (action === "invert" ? "Principal candidate · " + r.source + "   ·   " : "") + "C′   ·   4 lanes checked   ·   JEPA ranked   ·   Bindings saved";
                return;
            }
            if (data.error) {
                failed = true;
                message = data.error;
                return;
            }
            if (action === "calculate" || action === "accept") {
                bindings = [];
                current = data;
                restore();
                if (action === "accept")
                    input.text = data.source;
                engineApi.saveDraft(input.text);
                device = data.device;
                message = "C′ exact   ·   Surface round trip checked   ·   Saved locally";
                if (page !== 4 && !(page === 5 && scope.currentIndex === 1))
                    go(0);
            } else if (action === "search" || action === "solve" || action === "sweep") {
                readingPage = data.mathSize === undefined ? null : data;
                results = data.matches;
                hits.positionViewAtBeginning();
                queryKind = data.lookup ? "search" : action;
                restore();
                message = results.length + " matches   ·   " + (action === "solve" ? "Constructive JEPA ranking   ·   C′ checked" : root.readingPage ? "Mathematical constructions" : "Local index and study");
                if (data.lookup)
                    message = results.length + " saved matches for the displayed value";
                else if (action === "solve")
                    device = data.device;
                if (action === "sweep") {
                    message = data.total + " permutations   ·   " + data.valid + " valid wires   ·   " + results.length + " arithmetic readings";
                    device = "CUDA cell sweep";
                }
            } else if (action === "inspect" || action === "receipt") {
                if (action === "receipt") {
                    queryKind = "receipt";
                    go(0);
                }
                preview = data;
                selectNode(data.nodes.length - 1);
                device = data.device;
                message = data.recovered || "Preview   ·   Original preserved";
            } else if (action === "graph") {
                showArchive(data);
                message = links.length + " directed links";
            }
        }
    }
    Component.onCompleted: {
        useOperator("×");
        evaluate();
    }
    Shortcut {
        sequence: "Ctrl+Return"
        context: Qt.ApplicationShortcut
        onActivated: root.evaluate()
    }
    Shortcut {
        sequence: "Ctrl+F"
        context: Qt.ApplicationShortcut
        onActivated: {
            root.go(1);
            query.forceActiveFocus();
        }
    }
    Shortcut {
        sequence: "Escape"
        context: Qt.ApplicationShortcut
        onActivated: {
            if (engineApi.busy)
                engineApi.cancel();
            else {
                root.restore();
                root.go(0);
            }
        }
    }
    component Caption: Label {
        font.pixelSize: 11
        font.letterSpacing: 1.3
        font.bold: true
        color: root.muted
    }
    component Body: Label {
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        lineHeight: 1.15
        font.pixelSize: 15
        textFormat: Text.PlainText
    }
    component Code: TextArea {
        Layout.fillWidth: true
        readOnly: true
        selectByMouse: true
        wrapMode: TextEdit.WrapAnywhere
        font.family: "monospace"
        font.pixelSize: 14
        color: root.accent
        padding: 0
        background: null
    }
    component Action: Button {
        flat: true
        highlighted: true
        font.capitalization: Font.MixedCase
    }
    component Divider: Rectangle {
        Layout.fillWidth: true
        height: 1
        color: "#39404f"
    }
    component ResultRow: ItemDelegate {
        required property var modelData
        width: ListView.view.width
        height: 64
        highlighted: ListView.isCurrentItem
        contentItem: Column {
            spacing: 5
            Label {
                width: parent.width
                elide: Text.ElideRight
                text: (modelData.label || modelData.source || "") + (modelData.family ? "    →    " + root.familyValue(modelData.family) : "")
                font.pixelSize: 16
            }
            Label {
                width: parent.width
                elide: Text.ElideRight
                color: root.muted
                font.family: "monospace"
                text: (modelData.word || modelData.entity || modelData.lane || "") + (modelData.distance !== undefined ? "     Δ (" + modelData.distance + ")" : "")
            }
        }
    }
    header: Rectangle {
        color: root.panel
        height: 66
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 22
            anchors.rightMargin: 18
            spacing: 12
            Label {
                text: "SHADOWS"
                font.letterSpacing: 3
                font.bold: true
                font.pixelSize: 17
            }
            Label {
                text: "v3"
                color: root.accent
            }
            TabBar {
                id: tabs
                onCurrentIndexChanged: {
                    if (currentIndex === 5 && scope.currentIndex === 4 && !engineApi.busy && !root.universe.length && !testing)
                        root.ask("atlas", "");
                    if (!root.visible || testing)
                        return;
                    if (currentIndex === 2 && (!root.bindings.length || root.bindings[0].operator !== root.op.operator))
                        root.refreshLane();
                    if (currentIndex === 5 && scope.currentIndex === 0 && !root.bindings.length)
                        root.refreshLane();
                }
                Layout.fillWidth: true
                Repeater {
                    model: ["Calculator", "Inverse", "Four lanes", "Pascal 3D", "Ontology", "Mapped"]
                    TabButton {
                        text: modelData
                        font.capitalization: Font.MixedCase
                    }
                }
            }
            Action {
                text: "Detach ↗"
                onClicked: {
                    detached.show();
                    detached.raise();
                    detached.requestActivate();
                }
            }
        }
    }
    footer: Rectangle {
        height: 42
        color: root.panel
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 20
            anchors.rightMargin: 16
            Label {
                text: root.message
                Layout.fillWidth: true
                elide: Text.ElideRight
                color: root.failed ? "#ff9486" : root.muted
            }
            Action {
                visible: engineApi.busy
                text: "Cancel"
                onClicked: engineApi.cancel()
            }
            Label {
                text: root.device
                color: root.accent
                font.family: "monospace"
            }
        }
    }
    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 20
        spacing: 12
        RowLayout {
            Layout.fillWidth: true
            spacing: 15
            TextField {
                id: input
                Layout.fillWidth: true
                font.pixelSize: 23
                selectByMouse: true
                maximumLength: 2147483647
                placeholderText: "Expression   ·   sin(1/2), pow(2,3), log(2,8)"
                text: engineApi.draft()
                enabled: !engineApi.busy
                onAccepted: root.evaluate()
                onTextEdited: {
                    root.message = "Draft changed   ·   Calculate to refresh the reference";
                    root.failed = false;
                }
            }
            Label {
                text: (root.current.value || "").startsWith("≈") ? root.current.display : "=  " + (root.current.display || "…")
                Layout.maximumWidth: root.width * .52
                wrapMode: Text.Wrap
                maximumLineCount: 3
                elide: Text.ElideRight
                font.pixelSize: text.length > 40 ? 17 : text.length > 22 ? 20 : 26
                color: root.accent
            }
            Button {
                highlighted: true
                text: "Calculate"
                enabled: !engineApi.busy
                onClicked: root.evaluate()
            }
        }
        Divider {}
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 18
            StackLayout {
                currentIndex: root.page
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumWidth: 0
                ColumnLayout {
                    RowLayout {
                        Caption {
                            text: "CONSTRUCTION   /   POSTORDER"
                            Layout.fillWidth: true
                        }
                        Action {
                            text: root.active.kind || root.active.domainError ? "Find construction →" : "Find inverses →"
                            enabled: !!root.active.value
                            onClicked: root.search(root.active.kind || root.active.domainError ? root.active.word : root.active.value)
                        }
                    }
                    Body {
                        text: root.active.source || ""
                        font.pixelSize: 21
                    }
                    ListView {
                        id: tree
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        spacing: 5
                        model: root.active.nodes || []
                        currentIndex: root.selected
                        ScrollBar.vertical: ScrollBar {}
                        delegate: ItemDelegate {
                            required property int index
                            required property var modelData
                            width: tree.width
                            height: 62
                            highlighted: index === root.selected
                            onClicked: root.selectNode(index)
                            contentItem: RowLayout {
                                spacing: 14
                                Label {
                                    text: String(index + 1).padStart(2, "0")
                                    font.family: "monospace"
                                    color: root.muted
                                }
                                Rectangle {
                                    Layout.preferredWidth: Math.min(110, modelData.depth * 24) + 2
                                    height: 1
                                    color: "#556174"
                                }
                                Label {
                                    text: modelData.name
                                    color: root.accent
                                    font.pixelSize: 22
                                    font.bold: true
                                }
                                Label {
                                    text: modelData.source === modelData.name ? "" : modelData.source
                                    Layout.fillWidth: true
                                    elide: Text.ElideMiddle
                                    color: root.muted
                                }
                                Label {
                                    text: modelData.display
                                    Layout.maximumWidth: tree.width * .65
                                    elide: Text.ElideRight
                                    font.pixelSize: 18
                                }
                            }
                        }
                    }
                    RowLayout {
                        Action {
                            text: "← Previous"
                            enabled: root.selected > 0
                            onClicked: root.selectNode(root.selected - 1)
                        }
                        Action {
                            text: "Next →"
                            enabled: root.selected < tree.count - 1
                            onClicked: root.selectNode(root.selected + 1)
                        }
                        Item {
                            Layout.fillWidth: true
                        }
                        Action {
                            text: "Inspect operator"
                            enabled: !!root.term && root.catalog.some(o => o.operator === root.term.name)
                            onClicked: root.go(2)
                        }
                    }
                }
                ColumnLayout {
                    RowLayout {
                        TextField {
                            id: query
                            text: "7/10"
                            maximumLength: 2147483647
                            Layout.fillWidth: true
                            placeholderText: "Value, DTBR, cell#rank or proof ID"
                            onAccepted: root.search(text)
                        }
                        Action {
                            text: "Search"
                            onClicked: root.search(query.text)
                        }
                        Button {
                            highlighted: true
                            text: "Solve"
                            enabled: !engineApi.busy
                            onClicked: root.ask("solve", query.text)
                        }
                    }
                    RowLayout {
                        Action {
                            text: "Local history"
                            onClicked: root.search("")
                        }
                        Action {
                            text: "Archive"
                            onClicked: root.mathTotal ? root.search("readings:" + query.text.replace(/^readings:/, "")) : root.ask("search", "archive:" + query.text)
                        }
                        Action {
                            text: "7/10 study"
                            onClicked: root.search("7/10")
                        }
                        Action {
                            text: "Sweep cell"
                            enabled: !engineApi.busy
                            onClicked: {
                                if (!query.text.includes(","))
                                    query.text = (root.active.cell || [4, 1, 8, 4]).join(",");
                                root.ask("sweep", query.text.split("#")[0]);
                            }
                        }
                        Action {
                            text: "Proof events"
                            onClicked: root.search("proof:")
                        }
                        Action {
                            visible: !!root.readingPage && root.readingPage.mathOffset > 0
                            text: "Previous"
                            onClicked: root.pageBy(-100)
                        }
                        Action {
                            visible: !!root.readingPage?.mathMore
                            text: "Next"
                            onClicked: root.pageBy(100)
                        }
                        Item {
                            Layout.fillWidth: true
                        }
                        Label {
                            text: root.results.length + " hits"
                            color: root.muted
                        }
                    }
                    Body {
                        color: root.muted
                        text: root.readingPage ? "Archive readings " + (root.readingPage.mathSize ? root.readingPage.mathOffset + 1 : 0) + "–" + (root.readingPage.mathOffset + root.readingPage.mathSize) + "  ·  Select a reading to inspect its construction and primitive history." : query.text.startsWith("generated:") ? "Filter by operator or call count, e.g. generated:sin or generated:90. Select a construction to see its inverse checks." : query.text === "outputs:" ? root.proofCount + " imported proof bindings   ·   " + (root.outputCount - root.proofCount) + " calculation outputs including " + root.generatedCount + " generated   ·   Choose a row to follow its graph links." : root.queryKind === "solve" ? "JEPA orders verified alternatives by latent distance. Select a result to preview." : "Search a source, value, DTBR word, cell or math ID. Archive pages retain all matching readings."
                    }
                    RowLayout {
                        visible: root.results.some(r => !!r.family)
                        Label {
                            text: "Study    x = 1/5     y = 1/2     u ="
                        }
                        ComboBox {
                            model: ["0", "1", "2"]
                            currentIndex: 1
                            onActivated: root.binding = currentIndex
                        }
                        Label {
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                            text: "Reference fixed at 7/10"
                            color: root.muted
                        }
                    }
                    ListView {
                        id: hits
                        Layout.fillHeight: true
                        Layout.fillWidth: true
                        clip: true
                        model: root.results
                        ScrollBar.vertical: ScrollBar {}
                        delegate: ResultRow {
                            required property int index
                            enabled: !engineApi.busy
                            onClicked: {
                                hits.currentIndex = index;
                                root.inspect(modelData);
                            }
                        }
                        Label {
                            visible: !hits.count
                            anchors.centerIn: parent
                            text: "No results yet   ·   Search or solve an exact value"
                            color: root.muted
                        }
                    }
                }
                ColumnLayout {
                    RowLayout {
                        Caption {
                            text: "ELEMENTARY OPERATOR"
                        }
                        ComboBox {
                            id: pick
                            onActivated: {
                                if (xPort.text === "3/2" && root.op.operator !== "arcosh")
                                    xPort.text = "1/2";
                                if (root.op.operator === "arcosh" && Number(xPort.text.split("/")[0]) / Number(xPort.text.split("/")[1] || 1) < 1)
                                    xPort.text = "3/2";
                                root.refreshLane();
                            }
                            model: root.catalog.map(o => o.operator)
                            Layout.preferredWidth: 165
                        }
                        Item {
                            Layout.fillWidth: true
                        }
                        Label {
                            text: "36 operators   /   144 forms"
                            color: root.muted
                        }
                    }
                    RowLayout {
                        TextField {
                            id: xPort
                            text: "1/2"
                            placeholderText: "x"
                            Layout.fillWidth: true
                            maximumLength: 24
                            onTextEdited: root.refreshLane(true)
                        }
                        TextField {
                            id: yPort
                            text: "3/4"
                            placeholderText: "y"
                            Layout.fillWidth: true
                            maximumLength: 24
                            onTextEdited: root.refreshLane(true)
                        }
                        Action {
                            text: "Run"
                            onClicked: root.refreshLane()
                        }
                        Action {
                            text: "Mapped →"
                            onClicked: root.mapScope(0)
                        }
                    }
                    RowLayout {
                        TextField {
                            id: targetValue
                            Layout.fillWidth: true
                            placeholderText: "Target z  ·  retain y"
                            maximumLength: 2147483647
                            onAccepted: if (solvePort.enabled)
                                solvePort.clicked()
                        }
                        Action {
                            id: solvePort
                            text: root.composite ? "Find constructions" : root.op.operator === "y" ? "Recover y" : "Recover input"
                            enabled: !engineApi.busy && !root.lanePending
                            onClicked: {
                                let target = root.laneResult && targetValue.text === root.laneResult.display ? root.laneResult.value : targetValue.text.trim();
                                if (root.composite || /[ij]$/i.test(target)) {
                                    root.search(root.laneResult?.domainError && target === root.laneResult.value ? root.laneResult.word : target);
                                    return;
                                }
                                root.sent = root.revision;
                                root.ask("invert", JSON.stringify([root.op.operator, target, yPort.text]));
                            }
                        }
                    }
                    RowLayout {
                        Label {
                            text: "Class depth N!"
                            color: root.muted
                        }
                        SpinBox {
                            id: factorialN
                            from: 0
                            to: 1000
                            value: 30
                            editable: true
                        }
                        Action {
                            text: "Project"
                            enabled: !engineApi.busy
                            onClicked: {
                                root.requestedLane = laneTabs.currentIndex;
                                root.ask("tree", JSON.stringify([input.text, factorialN.value, xPort.text, yPort.text]));
                            }
                        }
                        Label {
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                            text: root.classes ? root.classes.counts.join(" → ") + (root.classes.stable ? " · stable" : "") : ""
                        }
                        Action {
                            text: "Matrix"
                            visible: !!root.classes
                            onClicked: {
                                generation.value = 0;
                                matrix.open();
                            }
                        }
                    }
                    TabBar {
                        id: laneTabs
                        onCurrentIndexChanged: if (root.bindings.length)
                            root.updateLane()
                        Layout.fillWidth: true
                        Repeater {
                            model: root.laneLabels
                            TabButton {
                                text: modelData
                                font.capitalization: Font.MixedCase
                            }
                        }
                    }
                    RowLayout {
                        visible: !!root.laneResult
                        Body {
                            color: root.accent
                            text: root.laneResult ? root.laneResult.source + "   →   " + root.laneResult.display + "    ·    Δ (" + root.laneResult.distance + ")" : ""
                        }
                        Action {
                            id: useResult
                            enabled: !engineApi.busy
                            text: "Use result"
                            onClicked: {
                                input.text = root.laneResult.source;
                                if (root.laneResult.nested && !root.laneResult.outputId) {
                                    root.lanePending = false;
                                    root.requestedLane = root.laneResult.index;
                                    root.committingReplay = true;
                                    root.ask("tree", JSON.stringify([input.text, factorialN.value]));
                                    return;
                                }
                                root.current = root.laneResult;
                                root.preview = null;
                                engineApi.saveDraft(input.text);
                                root.go(0);
                            }
                        }
                        Action {
                            text: "Inverse"
                            onClicked: root.search(root.laneResult.domainError ? root.laneResult.word : root.laneResult.value)
                        }
                    }
                    ScrollView {
                        Layout.fillHeight: true
                        Layout.fillWidth: true
                        contentWidth: availableWidth
                        clip: true
                        ColumnLayout {
                            width: parent.width
                            spacing: 14
                            Body {
                                text: root.composite ? root.laneResult.source : root.lane.formula
                                font.pixelSize: 24
                                color: root.accent
                            }
                            Body {
                                text: root.composite ? "Postorder · " + root.laneResult.segments.length + " bound programs · " + root.laneResult.live.events.length + " events" : root.lane.meaning
                            }
                            Caption {
                                text: "DOMAIN"
                            }
                            Body {
                                text: root.branchNote
                            }
                            Caption {
                                text: "INVERSE"
                            }
                            Body {
                                text: root.laneResult?.domainError ? "Only the construction has an inverse address." : root.op.inverse
                            }
                            Caption {
                                text: "FORMULA SURFACE"
                            }
                            Code {
                                text: root.composite ? root.laneResult.word : root.lane.surface
                            }
                            Caption {
                                text: "CALL FRAME"
                            }
                            Code {
                                text: root.composite ? root.laneResult.live.word : root.lane.frame
                            }
                            RowLayout {
                                Action {
                                    text: "Invert surface"
                                    onClicked: root.search(root.composite ? root.laneResult.word : root.lane.surface)
                                }
                                Action {
                                    text: "Invert frame"
                                    onClicked: root.search(root.composite ? root.laneResult.live.word : root.lane.frame)
                                }
                            }
                            Caption {
                                text: "ADDRESSED FRAME"
                            }
                            Code {
                                text: root.composite ? root.laneResult.segments.map(s => "#" + (s.node + 1) + "  " + s.wire).join("\n") : root.lane.wire
                            }
                        }
                    }
                }
                ColumnLayout {
                    RowLayout {
                        Action {
                            text: "Inverse at point"
                            enabled: !engineApi.busy && (pascal.step > 0 || root.pathAddress?.word === "")
                            onClicked: root.lookupAddress(pascal)
                        }
                        Action {
                            text: root.liveMode ? "Show surface" : "Show execution"
                            enabled: !root.pinned && !!root.live.word
                            onClicked: {
                                root.pathAddress = null;
                                root.focusWord = "";
                                root.liveMode = !root.liveMode;
                            }
                        }
                        Label {
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                            color: root.muted
                            text: (root.pinned ? "Pinned · " : "") + (root.focusWord ? "Frame · " : root.liveMode ? "Execution · " : "Surface · ") + root.pathWord
                        }
                    }
                    SpaceView {
                        id: pascal
                        onLookup: key => root.search(key)
                        word: root.pathWord
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                    }
                }
                ColumnLayout {
                    Caption {
                        text: "ONTOLOGY   /   DIRECTED NEIGHBORHOOD"
                    }
                    RowLayout {
                        TextField {
                            id: entityField
                            Layout.fillWidth: true
                            placeholderText: "Archive node or proof ID"
                            enabled: !engineApi.busy
                            onAccepted: root.openLink(text)
                        }
                        Button {
                            text: "Expand"
                            enabled: entityField.enabled && entityField.text.trim().length > 0
                            onClicked: root.openLink(entityField.text)
                        }
                        Action {
                            text: "Back"
                            enabled: root.trail.length > 0 && !engineApi.busy
                            onClicked: root.back()
                        }
                        Action {
                            text: "Follow calculation"
                            visible: !!root.archive
                            enabled: !engineApi.busy
                            onClicked: {
                                root.follow();
                                root.message = root.entity;
                            }
                        }
                    }
                    Body {
                        maximumLineCount: 3
                        elide: Text.ElideMiddle
                        text: root.generated ? root.generated.source : root.archive ? (root.graphFocus?.label || root.entity) + "   ·   " + root.links.length + " links" : root.entity + "   ·   " + (root.active.lane ? root.laneLabels[root.active.index] : "Exact arithmetic") + "   ·   " + root.links.length + " terms"
                        color: root.accent
                    }
                    Action {
                        visible: !!root.archive?.history
                        text: "Inspect spatial history"
                        onClicked: events.open()
                    }
                    RowLayout {
                        visible: !!root.archive && (!!root.graphFocus?.retained || root.archive?.projections?.length > 1)
                        ComboBox {
                            Layout.fillWidth: true
                            visible: count > 1
                            model: (root.archive?.projections || []).map((v, i) => (v.group || (i === 0 ? "Primary" : "Linked")) + "  ·  " + (v.word ? v.word.slice(0, 32) : "Root") + (v.word.length > 32 ? "…" : ""))
                            currentIndex: root.archive?.choice || 0
                            onActivated: root.changeProjection(currentIndex)
                        }
                        Action {
                            visible: !!root.graphFocus?.retained
                            text: root.archive?.reading ? "Inspect history" : "Preview receipt"
                            enabled: !engineApi.busy
                            onClicked: root.ask("receipt", root.entity)
                        }
                    }
                    Body {
                        visible: !!root.proof && root.proof.node === root.entity
                        text: visible ? "PRODUCES   →   " + root.proof.target + "\n" + root.proof.word + "   ·   Slot " + root.proof.slot + "   ·   " + root.proof.output_event + "\nStatement audit   ·   " + root.proof.statement_status : ""
                    }
                    RowLayout {
                        Action {
                            visible: !!root.archive?.instances
                            text: "Operator readings →"
                            onClicked: root.search("readings:operator:" + root.archive.instances)
                        }
                        Action {
                            visible: !!root.generated
                            text: "Replay →"
                            enabled: !engineApi.busy
                            onClicked: {
                                let r = root.generated;
                                factorialN.value = Math.max(...r.indices);
                                root.inspect({
                                    nested: true,
                                    source: r.source,
                                    lane: r.lane
                                });
                            }
                        }
                        Action {
                            text: "Map links →"
                            enabled: root.links.some(l => !!l.word)
                            onClicked: root.mapScope(1)
                        }
                        Action {
                            text: "Graph node →"
                            visible: !root.archive && !!root.active.outputId
                            enabled: !engineApi.busy && !!root.graphFocus
                            onClicked: root.openLink(root.selected === root.localLinks.length - 1 ? root.active.outputId : root.graphFocus.entity)
                        }
                        Action {
                            text: "Spatial viewer →"
                            onClicked: root.mapScope(2)
                        }
                    }
                    RowLayout {
                        Action {
                            text: root.outputCount + " local + proof →"
                            onClicked: root.search("outputs:")
                        }
                        Action {
                            text: root.generatedCount + " generated →"
                            visible: root.generatedCount > 0
                            onClicked: root.search("generated:")
                        }
                        Label {
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                            color: root.muted
                            text: root.proofCount + " proof bindings · " + (root.outputCount - root.proofCount - root.generatedCount) + " other calculations"
                        }
                    }
                    RowLayout {
                        visible: root.mathTotal > 0
                        Action {
                            text: root.mathTotal.toLocaleString(Qt.locale(), "f", 0) + " archive readings →"
                            onClicked: root.search("readings:")
                        }
                        Repeater {
                            model: ["exact", "interval", "guard", "input"]
                            delegate: Action {
                                required property string modelData
                                text: modelData + " " + (root.readingCounts[modelData] || 0).toLocaleString(Qt.locale(), "f", 0)
                                onClicked: root.search("readings:" + modelData)
                            }
                        }
                    }
                    Body {
                        property var evidence: root.archive?.generation
                        visible: !!evidence
                        text: evidence ? "C′ · CUDA inverse verified · " + evidence.calls + " calls · JEPA distance (" + evidence.distance + ")\nClasses " + evidence.counts.join(" → ") + " · stable at " + evidence.indices.join("!, ") + "!" : ""
                    }
                    ListView {
                        id: neighbors
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        model: root.links
                        ScrollBar.vertical: ScrollBar {}
                        delegate: ResultRow {
                            enabled: !engineApi.busy
                            highlighted: !root.archive && root.selected === modelData.occurrence
                            onClicked: root.visit(modelData)
                        }
                    }
                }
                ColumnLayout {
                    RowLayout {
                        ComboBox {
                            id: scope
                            model: ["Four lanes", "Ontology links", "Spatial archive", "Inverse results", "Whole graph"]
                            Layout.preferredWidth: 185
                            onActivated: root.mapScope(currentIndex)
                        }
                        Label {
                            color: root.muted
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                            text: scope.currentIndex === 4 ? root.totals : root.flows.length + " flows" + (scope.currentIndex === 2 ? "  /  " + root.spatialTotal : "")
                        }
                        Action {
                            text: "Whole graph"
                            visible: scope.currentIndex !== 4
                            onClicked: root.mapScope(4)
                        }
                    }
                    RowLayout {
                        visible: scope.currentIndex === 4
                        TextField {
                            id: graphId
                            Layout.fillWidth: true
                            placeholderText: "Exact graph node or edge ID"
                            onAccepted: root.ask("locate", text)
                        }
                        Action {
                            text: "Locate"
                            onClicked: root.ask("locate", graphId.text)
                        }
                    }
                    RowLayout {
                        visible: scope.currentIndex === 4
                        Label {
                            text: "Occurrence"
                        }
                        SpinBox {
                            id: recordNo
                            editable: true
                            from: 1
                            to: root.graphFlow?.count || 1
                            enabled: !engineApi.busy
                            onValueModified: root.selectMember(value - 1)
                        }
                        ComboBox {
                            id: edgeList
                            Layout.fillWidth: true
                            model: root.member ? root.member.links.map(r => r.label) : []
                            displayText: count ? currentText : "Root · no incoming edges"
                        }
                        Action {
                            text: "Open link"
                            enabled: edgeList.count > 0
                            onClicked: {
                                root.go(4);
                                root.openLink(root.member.links[edgeList.currentIndex].entity);
                            }
                        }
                    }
                    ComboBox {
                        id: flowPick
                        enabled: !engineApi.busy
                        Layout.fillWidth: true
                        model: root.flows.map(r => r.label)
                        currentIndex: root.selectedFlow
                        onActivated: root.chooseFlow(currentIndex)
                    }
                    SpaceView {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        flows: root.flows
                        chosen: root.selectedFlow
                        word: root.selectedMap ? root.selectedMap.word : ""
                        onPicked: row => root.chooseFlow(row)
                        Label {
                            anchors.centerIn: parent
                            visible: !root.flows.length
                            color: root.accent
                            text: scope.currentIndex === 1 ? "Expand a node in Ontology first" : scope.currentIndex === 3 ? "Run an inverse search first" : "Waiting for mapped data"
                        }
                    }
                    RowLayout {
                        Action {
                            text: "Trace in Pascal"
                            enabled: !!root.selectedMap
                            onClicked: root.viewWord(root.selectedMap.word)
                        }
                        Action {
                            text: "Search word"
                            enabled: !!root.selectedMap && !!root.selectedMap.word
                            onClicked: root.search(root.selectedMap.word)
                        }
                        Action {
                            text: "Inspect result"
                            visible: scope.currentIndex === 3 && !!root.selectedMap && !root.selectedMap.entity
                            enabled: !engineApi.busy
                            onClicked: {
                                root.go(1);
                                root.inspect(root.selectedMap);
                            }
                        }
                        Action {
                            text: "Open node"
                            visible: !!root.selectedMap && !!root.selectedMap.entity
                            onClicked: {
                                root.go(4);
                                if (scope.currentIndex === 3)
                                    root.inspect(root.selectedMap);
                                else
                                    root.visit(root.selectedMap);
                            }
                        }
                    }
                }
            }
            Rectangle {
                color: root.panel
                radius: Math.min(12, paletteSource.radius)
                Layout.preferredWidth: Math.min(354, root.width * .31)
                Layout.fillHeight: true
                ScrollView {
                    anchors.fill: parent
                    anchors.margins: 18
                    clip: true
                    contentWidth: availableWidth
                    ColumnLayout {
                        width: parent.width
                        spacing: 14
                        Caption {
                            text: root.page === 4 && root.generated ? "GENERATED OUTPUT" : root.page === 5 ? "MAPPED UNIVERSE" : root.page === 2 ? "OPERATOR RECORD" : root.preview ? "PREVIEW" : "REFERENCE"
                        }
                        Body {
                            text: root.page === 5 ? (root.selectedMap ? root.selectedMap.label : "No selection") : root.page === 2 ? root.op.operator : root.page === 4 ? (root.generated ? root.generated.display : root.archive ? (root.graphFocus?.label || root.entity) : root.entity) : root.active.source || "…"
                            font.pixelSize: 21
                        }
                        Body {
                            visible: !!root.preview && root.page !== 5 && root.page !== 4
                            text: (root.previewFamily ? root.previewFamily + " at u=" + root.binding + " → " + root.familyValue(root.previewFamily) + "   ·   " : "") + "Value  " + (root.active.display || "")
                            color: root.accent
                        }
                        RowLayout {
                            visible: !!root.preview && root.page !== 5 && root.page !== 4
                            Action {
                                text: "Restore"
                                onClicked: root.restore()
                            }
                            Button {
                                text: root.queryKind === "solve" && !root.preview?.operator ? "Save && load" : "Load draft"
                                onClicked: {
                                    if (root.queryKind === "solve" && !root.preview.operator)
                                        root.ask("accept", root.preview.word);
                                    else {
                                        input.text = root.preview.source;
                                        root.go(0);
                                        root.message = "Preview loaded into draft   ·   Calculate to save";
                                    }
                                }
                            }
                        }
                        Divider {}
                        Caption {
                            text: root.page === 5 ? "RELATIONSHIP" : root.page === 2 ? "FRAME ADDRESS" : root.page === 4 ? "GRAPH SCOPE" : "SELECTED TERM"
                        }
                        Body {
                            text: root.page === 5 ? (root.selectedMap ? (root.selectedMap.edge || root.selectedMap.group || "History") + (root.selectedMap.value ? "   ·   " + (root.selectedMap.display || root.selectedMap.value) : "") + (root.selectedMap.slot !== undefined ? "   ·   block " + root.selectedMap.block + " / port " + root.selectedMap.slot : "") : "") : root.page === 2 ? root.op.recipe : root.page === 4 ? (root.generated ? root.generated.op + " · " + root.generated.lane + " · " + root.generated.calls + " calls" : root.archive ? (root.proof ? "Proof output → " + root.proof.target : root.graphFocus && root.graphFocus.arity !== undefined ? "Block 1 · " + root.graphFocus.arity + " incoming edges" : "Directed archive neighborhood") : root.graphFocus ? root.graphFocus.label : "No selection") : root.term ? root.term.source + "  =  " + root.term.display : "Select a construction"
                        }
                        Code {
                            visible: root.page !== 2 && root.page !== 4 && root.page !== 5
                            text: root.term ? root.term.word : ""
                        }
                        Caption {
                            text: root.page === 5 ? "PROJECTED WORD" : root.page === 2 ? "CALL FRAME" : root.page === 4 ? (root.archive ? "GRAPH ADDRESS" : !root.active.operator ? "TERM SURFACE" : root.selected === root.localLinks.length - 1 ? "EXECUTION FRAME" : "CALL FRAME") : "FULL SURFACE WORD"
                        }
                        Code {
                            visible: !root.generated || root.page !== 4
                            text: root.page === 5 ? (root.selectedMap ? root.selectedMap.word : "") : root.page === 2 ? (root.composite ? root.laneResult.live.word : root.lane.frame) : root.page === 4 ? root.graphWord : root.page === 3 ? root.pathWord : root.active.word || ""
                        }
                        Caption {
                            visible: root.page === 4 && !!root.generated
                            text: root.graphWord.slice(0, 60) + (root.graphWord.length > 60 ? "…  (" + root.graphWord.length + " events)" : "")
                            font.family: "monospace"
                            color: root.accent
                        }
                        Caption {
                            text: "D    T    B    R    /    ZERO-BASED RANK"
                        }
                        Body {
                            property var loc: root.page === 5 ? root.selectedMap : root.page === 2 ? (root.composite ? root.laneResult.live : root.lane.frame_address) : root.page === 4 ? root.graphFocus : root.page === 3 && root.pathAddress?.word === root.pathWord ? root.pathAddress : root.page === 3 && root.pathWord === root.live.word && root.live.cell ? root.live : root.active
                            maximumLineCount: root.page === 4 && root.generated ? 3 : 2147483647
                            elide: Text.ElideMiddle
                            ToolTip.visible: rankHover.hovered
                            ToolTip.text: text
                            HoverHandler {
                                id: rankHover
                            }
                            text: loc && loc.cell ? "(" + loc.cell.join(", ") + ")   ·   " + loc.rank : "No address selected"
                            font.family: "monospace"
                        }
                        Divider {}
                        Body {
                            color: root.muted
                            text: root.page === 5 ? "Select a point again to cycle through overlapping records. The list preserves every binding." : root.page === 2 ? (root.continued ? root.branchNote : root.op.retention) : root.page === 4 ? (root.archive ? "Follow an edge or search this address for other bindings." : root.graphWord ? "Select a term to inspect its address. Numbers identify occurrences in this calculation." : "Literal inputs have no independent call frame.") : "A cell records counts. Rank recovers the ordered surface. Execution bindings are separate."
                        }
                        Caption {
                            text: root.live.group || (root.active.operator ? "C′ CALL EVENTS" : "SIGNED EXECUTION")
                            visible: root.page !== 2 && root.page !== 4 && root.page !== 5
                        }
                        Body {
                            visible: root.page !== 2 && root.page !== 4 && root.page !== 5
                            text: root.live.limit ? "Beyond interactive replay budget" : root.live.events ? root.live.events.length + " events   ·   seed ports " + root.live.seeds.join(", ") : "No execution"
                        }
                        Code {
                            visible: root.page !== 2 && root.page !== 4 && root.page !== 5
                            text: (root.live.word || "").slice(0, 160) + ((root.live.word || "").length > 160 ? "…" : "")
                        }
                        Action {
                            visible: !!root.live.events && root.page !== 2 && root.page !== 4 && root.page !== 5
                            text: "Inspect events"
                            onClicked: events.open()
                        }
                        Action {
                            visible: !!root.live.word && root.page !== 2 && root.page !== 4 && root.page !== 5
                            text: "Find matching executions"
                            onClicked: root.search((root.active.operator ? "" : "live:") + root.live.word)
                        }
                        Action {
                            visible: root.page !== 5
                            enabled: root.page !== 4 || root.pinned || !!root.graphWord
                            text: root.pinned ? "Follow selection" : "Pin visible path"
                            onClicked: {
                                if (!root.pinned)
                                    root.pinWord = root.viewerWord;
                                root.pinned = !root.pinned;
                            }
                        }
                        Action {
                            text: "Inverse at address"
                            visible: root.page === 4 && (!!root.graphWord || !!root.archive?.reading)
                            onClicked: root.search(root.graphWord || "cell:0,0,0,0")
                        }
                        Action {
                            visible: root.page !== 5
                            text: "View in Pascal 3D →"
                            enabled: root.page !== 4 || !!root.graphWord || !!root.archive?.reading
                            onClicked: {
                                if (root.page === 2)
                                    root.viewWord(root.composite ? root.laneResult.live.word : root.lane.frame);
                                else if (root.page === 4)
                                    root.viewWord(root.graphWord);
                                else {
                                    root.pathAddress = null;
                                    root.focusWord = "";
                                    root.go(3);
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    Dialog {
        id: matrix
        background: Rectangle {
            color: "#202530"
            border.color: "#586476"
            radius: 10
        }
        Overlay.modal: Rectangle {
            color: "#a0000000"
        }
        modal: true
        title: "Ordered operator classes"
        anchors.centerIn: Overlay.overlay
        width: Math.min(740, root.width - 80)
        height: Math.min(680, root.height - 60)
        standardButtons: Dialog.Close
        contentItem: ColumnLayout {
            RowLayout {
                Label {
                    text: "Generation"
                }
                SpinBox {
                    id: generation
                    from: 0
                    to: root.classes ? root.classes.levels.length - 1 : 0
                    onValueChanged: classPlot.requestPaint()
                }
                Label {
                    text: root.classes ? (root.classes.counts[generation.value] + " classes  ·  " + root.classes.index + "! requested") : ""
                }
            }
            Label {
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                text: "Rows and columns are postorder occurrences. Equal colors mark the same ordered class at this generation."
            }
            Canvas {
                id: classPlot
                Layout.fillWidth: true
                Layout.fillHeight: true
                onPaint: {
                    let ctx = getContext("2d");
                    ctx.reset();
                    if (!root.classes)
                        return;
                    let a = root.classes.levels[generation.value], size = Math.min(width, height) / a.length;
                    for (let i = 0; i < a.length; i++)
                        for (let j = 0; j < a.length; j++) {
                            ctx.fillStyle = Qt.hsla((a[i][j] * 0.6180339) % 1, .56, .62, 1);
                            ctx.fillRect(j * size, i * size, Math.max(1, size - 1), Math.max(1, size - 1));
                        }
                }
            }
        }
        onOpened: classPlot.requestPaint()
    }
    Dialog {
        id: events
        title: (root.inspectedHistory.group || "Primitive history") + " · " + (root.inspectedHistory.events || []).length + " events"
        modal: true
        anchors.centerIn: Overlay.overlay
        width: Math.min(700, root.width - 60)
        height: root.height - 100
        standardButtons: Dialog.Close
        contentItem: ListView {
            clip: true
            model: root.inspectedHistory.events || []
            header: Label {
                width: ListView.view.width
                padding: 8
                wrapMode: Text.WrapAnywhere
                font.family: "monospace"
                text: "Seed ports  " + (root.inspectedHistory.seeds || []).join(", ") + (root.inspectedHistory.ports ? "\nSigned pair  " + root.inspectedHistory.ports.join(" / ") : "") + (root.inspectedHistory.recipe ? "\nRecipe · U unit · E empty\n" + root.inspectedHistory.recipe : "") + (root.inspectedHistory.addressed ? "\nAddressed calls\n" + root.inspectedHistory.addressed : "")
            }
            ScrollBar.vertical: ScrollBar {}
            delegate: Label {
                required property int index
                required property var modelData
                width: ListView.view.width
                wrapMode: Text.WrapAnywhere
                padding: 8
                font.family: "monospace"
                text: (index + 1) + "    " + modelData[0] + "    site " + modelData[1] + (modelData.length > 2 ? "    endpoints " + modelData[2].join(", ") : "")
            }
        }
    }
    ApplicationWindow {
        id: detached
        visible: false
        width: 820
        height: 680
        title: "Shadows v3 · Universe"
        color: root.color
        Material.theme: Material.Dark
        Material.accent: root.accent
        SpaceView {
            anchors.fill: parent
            anchors.margins: 16
            onLookup: key => root.search(key)
            word: root.viewerWord
            flows: root.page === 5 ? root.flows : []
            chosen: root.selectedFlow
            onPicked: row => root.chooseFlow(row)
        }
        footer: Label {
            padding: 12
            text: (root.pinned ? "Pinned   " : "Following   ") + root.viewerWord
            elide: Text.ElideRight
        }
    }
    Timer {
        running: testing
        interval: 320
        repeat: true
        property int stage: 0
        onTriggered: {
            if (engineApi.busy || root.capture)
                return;
            if (root.failed) {
                console.error(root.message);
                stop();
                return;
            }
            if (stage === 0) {
                if (root.current.value !== "7/10")
                    return;
                root.capture = 1;
            }
            if (stage === 1)
                root.go(3);
            if (stage === 2)
                root.capture = 2;
            if (stage === 3) {
                root.useOperator("×");
                root.go(2);
            }
            if (stage === 4)
                root.capture = 3;
            if (stage === 5) {
                root.go(1);
                root.ask("solve", "7/10");
            }
            if (stage === 6) {
                if (root.results.length < 36)
                    return;
                root.inspect(root.results[0]);
            }
            if (stage === 7)
                root.capture = 4;
            if (stage === 8)
                root.search("proof:");
            if (stage === 9) {
                if (root.results.length !== root.proofCount)
                    return;
                root.inspect(root.results[0]);
            }
            if (stage === 10 && engineApi.gpuTest)
                root.ask("sweep", "4,1,8,4");
            if (stage === 11) {
                if (engineApi.gpuTest && root.results.length !== 5700)
                    return;
                input.text = "sin(1/2)";
                root.evaluate();
            }
            if (stage === 12) {
                if (root.bindings.length !== 4)
                    return;
                root.go(2);
                laneTabs.currentIndex = 2;
            }
            if (stage === 13)
                root.capture = 6;
            if (stage === 14)
                root.mapScope(0);
            if (stage === 15)
                root.capture = 7;
            if (stage === 16 && engineApi.hasGraph)
                root.mapScope(2);
            if (stage === 17 && engineApi.hasGraph) {
                if (root.spatialRows.length !== 8357)
                    return;
                root.capture = 8;
            }
            if (stage === 18 && engineApi.hasGraph) {
                root.openLink(root.spatialRows[0].entity);
            }
            if (stage === 19 && engineApi.hasGraph) {
                if (!root.links.length || root.links[0].word !== "DBD")
                    return;
                root.mapScope(1);
            }
            if (stage === 20) {
                root.sent = root.revision;
                root.ask("invert", JSON.stringify(["sin", "0.4794255386", "3/4"]));
            }
            if (stage === 21) {
                if (root.bindings[0].x !== "1/2")
                    return;
                root.search(root.bindings[0].word);
            }
            if (stage === 22) {
                if (!root.results.some(r => r.operator === "sin" && r.x === "1/2"))
                    return;
                input.text = "sin(avg(sqr(1/2),sqrt(1/4)))";
                root.evaluate();
            }
            if (stage === 23) {
                if (!root.composite || !root.classes.stable)
                    return;
                root.go(2);
            }
            if (stage === 24)
                root.capture = 9;
            if (stage === 25 && engineApi.hasGraph)
                root.mapScope(4);
            if (stage === 26 && engineApi.hasGraph) {
                if (!root.universe.length)
                    return;
                root.chooseFlow(1);
            }
            if (stage === 27 && engineApi.hasGraph) {
                if (!root.member || root.member.links.length !== 1)
                    return;
                root.capture = 10;
            }
            if (stage === 28 && engineApi.hasGraph)
                root.ask("locate", "proof:proposition:2_1");
            if (stage === 29 && engineApi.hasGraph && root.member.entity !== "proof:proposition:2_1")
                return;
            if (stage === 30) {
                root.go(2);
            }
            if (stage === 31) {
                root.go(2);
                matrix.open();
            }
            if (stage === 33)
                root.capture = 11;
            if (stage === 34) {
                matrix.close();
                root.go(0);
            }
            if (stage === 35) {
                input.text = "exp(i()*pi())";
                root.evaluate();
            }
            if (stage === 36)
                root.go(4);
            if (stage === 37) {
                if (root.entity !== input.text || root.links.length !== 4 || root.graphWord !== root.live.word || root.graphFocus.rank !== root.live.rank)
                    return;
                root.capture = 12;
            }
            if (stage === 38)
                root.mapScope(1);
            if (stage === 39) {
                if (root.flows.length !== 4 || root.selectedMap.word !== root.live.word)
                    return;
                root.capture = 13;
            }
            if (stage === 40) {
                root.go(4);
                root.visit(root.links[1]);
                if (root.graphWord !== root.active.segments[2].frame)
                    return;
                root.viewWord(root.graphWord);
            }
            if (stage === 41) {
                if (root.pathWord !== root.graphWord)
                    return;
                root.go(2);
                solvePort.clicked();
            }
            if (stage === 42) {
                if (!root.results.some(r => r.source === input.text))
                    return;
                root.go(4);
                if (engineApi.hasGraph)
                    root.openLink("proof:proposition:2_1");
            }
            if (stage === 43) {
                if (engineApi.hasGraph) {
                    if (!root.proof || !root.links.length || root.graphWord !== "DDBRR")
                        return;
                    root.back();
                }
                if (root.archive || root.links.length !== 4)
                    return;
                input.text = "1+2*3";
                root.evaluate();
            }
            if (stage === 44) {
                if (root.page !== 4 || root.links.length !== 5 || root.graphWord !== root.current.word)
                    return;
                laneTabs.currentIndex = 0;
                input.text = "sin(1/2)";
                root.evaluate();
            }
            if (stage === 45) {
                if (root.page !== 4 || root.links.length !== 1)
                    return;
                laneTabs.currentIndex = 3;
            }
            if (stage === 46) {
                if (root.graphWord !== root.bindings[3].live.word || root.graphFocus.entity === root.bindings[0].ontology[0].entity)
                    return;
                root.search("outputs:");
            }
            if (stage === 47) {
                if (root.results.length !== root.outputCount || root.outputCount <= root.proofCount)
                    return;
                root.inspect(root.results[0]);
            }
            if (stage === 48) {
                if (!root.archive || !root.graphWord || !root.links.length)
                    return;
                root.viewWord(root.graphWord);
            }
            if (stage === 49)
                root.lookupAddress(pascal);
            if (stage === 50) {
                if (!root.results.some(r => r.binding))
                    return;
                root.mapScope(4);
            }
            if (stage === 51)
                root.ask("locate", root.current.outputId);
            if (stage === 52) {
                if (root.member?.entity !== root.current.outputId)
                    return;
                input.text = "pi()";
                root.evaluate();
            }
            if (stage === 53) {
                if (!root.current.display.startsWith("π ≈ "))
                    return;
                root.go(4);
            }
            if (stage === 54) {
                root.capture = 14;
            }
            if (stage === 55) {
                root.viewWord(root.graphWord);
                pascal.ordered = false;
            }
            if (stage === 56)
                root.lookupAddress(pascal);
            if (stage === 57) {
                if (!root.results.some(r => r.entity === root.current.outputId))
                    return;
                root.search("outputs:");
            }
            if (stage === 58)
                root.capture = 15;
            if (stage === 59 && root.generatedCount)
                root.search("generated:chain");
            if (stage === 60 && root.generatedCount) {
                if (!root.results.length)
                    return;
                root.capture = 16;
            }
            if (stage === 61 && root.generatedCount)
                root.inspect(root.results[0]);
            if (stage === 62 && root.generatedCount) {
                if (!root.archive?.generation?.calls || !root.graphWord)
                    return;
                root.capture = 17;
            }
            if (stage === 63) {
                input.text = "uncommitted draft";
                root.inspect({
                    nested: true,
                    source: "sin(sqr(1/2))",
                    lane: root.catalog[0].lanes[2].lane
                });
            }
            if (stage === 64) {
                if (input.text !== "uncommitted draft" || !root.preview?.nested || root.current.source !== "pi()" || root.preview.index !== 2)
                    return;
                root.search(root.current.word);
            }
            if (stage === 65) {
                let row = root.results.find(v => v.entity === root.current.outputId);
                if (!row)
                    return;
                root.inspect(row);
            }
            if (stage === 66) {
                if (root.graphWord !== root.current.word || !root.graphFocus.retained)
                    return;
                root.capture = 18;
            }
            if (stage === 67)
                root.ask("receipt", root.entity);
            if (stage === 68) {
                if (root.preview?.outputId !== root.current.outputId || input.text !== "uncommitted draft")
                    return;
                root.search("proof:");
            }
            if (stage === 69)
                root.mapScope(3);
            if (stage === 70) {
                if (root.flows.length !== root.proofCount)
                    return;
                root.inspect({
                    nested: true,
                    source: "sin(sqr(1/2))",
                    lane: root.catalog[0].lanes[2].lane
                });
            }
            if (stage === 71)
                useResult.clicked();
            if (stage === 72) {
                if (!root.current.outputId || root.current.index !== 2 || root.current.source !== "sin(sqr(1/2))" || root.page !== 0)
                    return;
                root.ask("receipt", root.current.outputId);
            }
            if (stage === 73) {
                if (root.preview?.outputId !== root.current.outputId)
                    return;
                input.text = "arctan(i())";
                root.evaluate();
            }
            if (stage === 74) {
                if (root.bindings.length !== 4 || !root.bindings.every(r => r.domainError && r.outputId && r.raw === null))
                    return;
                root.search(root.current.word);
            }
            if (stage === 75) {
                if (!root.results.some(r => r.entity === root.current.outputId))
                    return;
                input.text = "arcsin(pi())";
                root.evaluate();
            }
            if (stage === 76) {
                if (root.bindings.length !== 4 || !root.bindings.every(r => r.source === "arcsin(pi())" && !r.domainError && r.display.includes("i")))
                    return;
                root.go(2);
                if (root.mathTotal)
                    root.search("readings:7/10");
            }
            if (stage === 77 && root.mathTotal) {
                if (!root.readingPage?.mathMore)
                    return;
                root.pageBy(100);
            }
            if (stage === 78 && root.mathTotal) {
                if (root.readingPage?.mathOffset !== 100)
                    return;
                root.inspect(root.results[0]);
            }
            if (stage === 79 && root.mathTotal) {
                if (!root.archive?.reading || !root.graphWord)
                    return;
                root.capture = 19;
            }
            if (stage === 80 && root.mathTotal)
                root.ask("receipt", root.entity);
            if (stage === 81) {
                if (root.mathTotal && (!root.preview?.live?.recipe || root.preview.value !== "7/10"))
                    return;
                if (root.mathTotal) {
                    root.liveMode = true;
                    root.go(3);
                }
            }
            if (stage === 82 && root.mathTotal) {
                if (root.pathWord !== root.live.word)
                    return;
                root.capture = 20;
                root.lookupAddress(pascal);
            }
            if (stage === 83 && root.mathTotal) {
                if (!root.results.some(r => r.entity === root.preview?.outputId || r.role === "execution"))
                    return;
            }
            if (stage === 84) {
                root.capture = 5;
            }
            stage++;
        }
    }
}
