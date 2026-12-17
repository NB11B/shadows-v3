import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Item {
    id: view
    property var flows: []
    property int chosen: -1
    property var targets: []
    signal picked(int row)
    signal lookup(string key)
    property var addresses: []
    onFlowsChanged: plot.requestPaint()
    onChosenChanged: plot.requestPaint()
    property string word: ""
    property int step: word.length
    property real yaw: -0.23
    property real pitch: 0.42
    property real zoom: 1
    property bool ordered: true
    readonly property string lookupKey: {
        let w = word.slice(0, step);
        return !w ? "" : ordered ? w : "cell:" + ["D", "T", "B", "R"].map(c => w.split(c).length - 1).join(",");
    }
    property var colors: ["#86bafb", "#5bdbbf", "#bd9af5", "#f28876"]
    property string letters: "DTBR"
    onWordChanged: {
        step = word.length;
        plot.requestPaint();
    }
    onStepChanged: plot.requestPaint()
    onOrderedChanged: plot.requestPaint()
    onYawChanged: plot.requestPaint()
    onPitchChanged: plot.requestPaint()
    onZoomChanged: plot.requestPaint()
    ColumnLayout {
        anchors.fill: parent
        RowLayout {
            Button {
                text: view.ordered ? "Ordered addresses" : "Pascal cells"
                onClicked: view.ordered = !view.ordered
            }
            Label {
                text: "Drag to rotate    ·    Wheel to zoom"
                color: "#adb7c7"
                Layout.fillWidth: true
                elide: Text.ElideRight
            }
            Button {
                text: "Reset"
                onClicked: {
                    view.yaw = -0.23;
                    view.pitch = 0.42;
                    view.zoom = 1;
                }
            }
        }
        Canvas {
            id: plot
            Layout.fillWidth: true
            Layout.fillHeight: true
            onPaint: {
                const ctx = getContext("2d");
                ctx.reset();
                const cos = Math.cos(view.yaw), sin = Math.sin(view.yaw);
                const gutter = view.flows.length ? Math.min(155, width * .27) : 0;
                const size = Math.min(width - gutter, height) * 0.56 * view.zoom;
                const corners = [[0, 1, 0], [-0.8165, -1 / 3, 0.4714], [0.8165, -1 / 3, 0.4714], [0, -1 / 3, -0.9428]];
                function project(v) {
                    let z = v[0] * sin + v[2] * cos;
                    return [(width + gutter) / 2 + size * (v[0] * cos - v[2] * sin), height * 0.62 - size * (v[1] * Math.cos(view.pitch) - z * Math.sin(view.pitch))];
                }
                const pts = corners.map(project);
                function dot(p, r, color) {
                    ctx.fillStyle = color;
                    ctx.beginPath();
                    ctx.arc(p[0], p[1], r, 0, Math.PI * 2);
                    ctx.fill();
                }
                function line(a, b, color, w) {
                    ctx.strokeStyle = color;
                    ctx.lineWidth = w;
                    ctx.beginPath();
                    ctx.moveTo(a[0], a[1]);
                    ctx.lineTo(b[0], b[1]);
                    ctx.stroke();
                }
                let addresses = [];
                function walk(p, d, group, word, mass) {
                    if (!d) {
                        dot(p, 1.55, view.colors[group]);
                        if (!view.flows.length)
                            addresses.push([p, word]);
                        return;
                    }
                    let a = 2 * mass;
                    pts.forEach((v, i) => walk([(p[0] * a + v[0]) / (a + 1), (p[1] * a + v[1]) / (a + 1)], d - 1, i, word + view.letters[i], a + 1));
                }
                ctx.globalAlpha = 0.49;
                if (view.ordered)
                    walk(project([0, 0, 0]), 6, 0, "", 0);
                else {
                    let n = Math.max(1, Math.min(24, view.step));
                    for (let d = 0; d <= n; d++)
                        for (let t = 0; t <= n - d; t++)
                            for (let b = 0; b <= n - d - t; b++) {
                                let c = [d, t, b, n - d - t - b], p = [0, 0];
                                for (let j = 0; j < 4; j++)
                                    for (let k = 0; k < 2; k++)
                                        p[k] += pts[j][k] * c[j] / n;
                                dot(p, 2, view.colors[c.indexOf(Math.max(...c))]);
                                if (!view.flows.length)
                                    addresses.push([p, "cell:" + c.join(",")]);
                            }
                }
                ctx.globalAlpha = 1;
                pts.forEach((p, i) => {
                    for (let j = 0; j < i; j++)
                        line(p, pts[j], "#536074", 1);
                    ctx.fillStyle = view.colors[i];
                    ctx.font = "bold 17px monospace";
                    ctx.fillText(view.letters[i], p[0] - 5, p[1] - 9);
                });
                if (view.flows.length) {
                    let groups = [], counts = {}, targets = [];
                    for (let r of view.flows) {
                        let g = r.group || "History";
                        if (!groups.includes(g))
                            groups.push(g);
                        counts[g] = (counts[g] || 0) + (r.count || 1);
                    }
                    let gap = height / (groups.length + 1);
                    groups.forEach((g, i) => {
                        let y = (i + 1) * gap;
                        ctx.fillStyle = "#202c31";
                        ctx.fillRect(2, y - 24, gutter - 6, 48);
                        ctx.strokeStyle = view.colors[i % 4];
                        ctx.lineWidth = 1;
                        ctx.strokeRect(2, y - 24, gutter - 6, 48);
                        ctx.fillStyle = "#e9efef";
                        ctx.font = "bold 12px sans-serif";
                        ctx.fillText(g.slice(0, Math.floor(gutter / 8)), 10, y - 3);
                        ctx.font = "11px monospace";
                        ctx.fillText(counts[g] + " paths", 10, y + 13);
                    });
                    function draw(r, i) {
                        let ix = groups.indexOf(r.group || "History"), y = (ix + 1) * gap;
                        let v = project([0, 0, 0]), weight = 0;
                        for (let ch of (i === view.chosen ? view.word : r.word) || "") {
                            let corner = pts[view.letters.indexOf(ch)];
                            if (!corner)
                                continue;
                            let a = view.ordered ? Math.min(2 * weight, 1e16) : weight;
                            v = [(a * v[0] + corner[0]) / (a + 1), (a * v[1] + corner[1]) / (a + 1)];
                            weight = a + 1;
                        }
                        targets[i] = v;
                        let on = i === view.chosen, c = on ? "#ffe370" : view.colors[ix % 4];
                        ctx.globalAlpha = on ? 1 : Math.min(.6, 10 / view.flows.length);
                        ctx.strokeStyle = c;
                        ctx.lineWidth = on ? 2 : 1;
                        ctx.beginPath();
                        ctx.moveTo(gutter - 4, y);
                        ctx.bezierCurveTo(gutter + 45, y, v[0] - 55, v[1], v[0], v[1]);
                        ctx.stroke();
                        ctx.globalAlpha = on ? 1 : .78;
                        dot(v, on ? 6 : 3, c);
                    }
                    view.flows.forEach((r, i) => {
                        if (i !== view.chosen)
                            draw(r, i);
                    });
                    if (view.flows[view.chosen])
                        draw(view.flows[view.chosen], view.chosen);
                    view.targets = targets;
                    ctx.globalAlpha = 1;
                } else
                    view.targets = [];
                let last = project([0, 0, 0]), mass = 0;
                for (let i = 0; i < view.step; i++) {
                    let v = pts[view.letters.indexOf(view.word[i])];
                    if (!v)
                        break;
                    let a = view.ordered ? Math.min(2 * mass, 1e16) : mass;
                    let p = [(last[0] * a + v[0]) / (a + 1), (last[1] * a + v[1]) / (a + 1)];
                    mass = a + 1;
                    line(last, p, "#ffd77b", 1.6);
                    last = p;
                }
                dot(last, 7, "#171921");
                dot(last, 4, "#ffe370");
                if (view.step && !view.flows.length) {
                    addresses.push([last, view.lookupKey]);
                }
                view.addresses = addresses;
            }
            MouseArea {
                anchors.fill: parent
                property point origin
                onPressed: mouse => origin = Qt.point(mouse.x, mouse.y)
                onPositionChanged: mouse => {
                    view.yaw += (mouse.x - origin.x) / 120;
                    view.pitch += (mouse.y - origin.y) / 120;
                    origin = Qt.point(mouse.x, mouse.y);
                }
                onClicked: mouse => {
                    let nearest = "", radius = 8;
                    for (let [v, key] of view.addresses) {
                        let d = Math.hypot(mouse.x - v[0], mouse.y - v[1]);
                        if (d <= radius) {
                            radius = d;
                            nearest = key;
                        }
                    }
                    if (nearest) {
                        view.lookup(nearest);
                        return;
                    }
                    let matches = [];
                    view.targets.forEach((v, i) => {
                        if (Math.hypot(mouse.x - v[0], mouse.y - v[1]) < 10)
                            matches.push(i);
                    });
                    if (matches.length)
                        view.picked(matches[(matches.indexOf(view.chosen) + 1) % matches.length]);
                }
                onWheel: wheel => view.zoom = Math.max(.4, Math.min(4, view.zoom * (wheel.angleDelta.y > 0 ? 1.1 : 0.91)))
            }
        }
        RowLayout {
            Button {
                text: "−"
                onClicked: view.step = Math.max(0, view.step - 1)
            }
            Slider {
                Layout.fillWidth: true
                from: 0
                to: view.word.length
                value: view.step
                stepSize: 1
                onMoved: view.step = value
            }
            Button {
                text: "+"
                onClicked: view.step = Math.min(view.word.length, view.step + 1)
            }
            Label {
                text: "Prefix " + view.step + " / " + view.word.length
            }
        }
        Label {
            text: view.ordered ? "Ordered background · depth 6" : "Cell background · depth " + Math.max(1, Math.min(24, view.step))
            color: "#adb7c7"
        }
    }
}
