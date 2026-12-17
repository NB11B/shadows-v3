import QtQuick

Item {
  id: root

  // Omarchy injects these properties and can move the widget between sections.
  property var bar: null
  property string moduleName: "nb11b.shadows-v3"
  property var settings: ({})
  property string fixedEdge: "center"
  readonly property bool vertical: bar ? bar.vertical : false
  readonly property int barSize: bar && bar.barSize > 0 ? bar.barSize : 28
  readonly property int slotSize: Math.max(1, Math.round(root.barSize * 0.85))

  // Fill the bar across its thickness, keeping the triangle upright on all edges.
  implicitWidth: root.vertical ? root.barSize : root.slotSize
  implicitHeight: root.vertical ? root.slotSize : root.barSize
  Accessible.role: Accessible.Button
  Accessible.name: "Open SHADOWS v3"
  Accessible.onPressAction: root.triggerPress(Qt.LeftButton)

  // The bar also forwards clicks here when its drag handler owns the pointer.
  function triggerPress(button: int) {
    if (button !== Qt.LeftButton || !root.bar) return
    root.bar.hideTooltip(root)
    root.bar.run("shadows-v3")
  }

  Text {
    anchors.centerIn: parent
    text: "△"
    textFormat: Text.PlainText
    color: root.bar ? root.bar.barForeground : palette.windowText
    font.family: root.bar ? root.bar.fontFamily : "sans-serif"
    font.pixelSize: Math.max(1, Math.round(root.barSize * 0.6))
  }

  MouseArea {
    anchors.fill: parent
    acceptedButtons: Qt.LeftButton
    cursorShape: Qt.PointingHandCursor
    hoverEnabled: true
    onEntered: if (root.bar) root.bar.showTooltip(root, "Open SHADOWS v3")
    onExited: if (root.bar) root.bar.hideTooltip(root)
    onClicked: function(mouse) { root.triggerPress(mouse.button) }
  }
}
