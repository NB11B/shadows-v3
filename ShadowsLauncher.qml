import QtQuick
import qs.Ui

BarWidget {
  id: root
  moduleName: "nb11b.shadows-v3"
  implicitWidth: button.implicitWidth
  implicitHeight: button.implicitHeight

  BarIconButton {
    id: button
    anchors.fill: parent
    bar: root.bar
    text: "△"
    tooltipText: "Open SHADOWS v3"
    onPressed: function(b) {
      if (b === Qt.LeftButton && root.bar)
        root.bar.run("shadows-v3")
    }
  }
}
