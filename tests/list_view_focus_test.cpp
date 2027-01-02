// From the repo root with Qt 6 on PATH (Linux):
//   "$(qtpaths --query QT_INSTALL_LIBEXECS)/moc" client/ui/controllers/listViewFocusController.h -o /tmp/moc_list.cpp
//   c++ -std=c++20 -fPIC -Iclient tests/list_view_focus_test.cpp client/utils/qmlUtils.cpp \
//       client/ui/controllers/listViewFocusController.cpp /tmp/moc_list.cpp $(pkg-config --cflags --libs Qt6Quick) -o /tmp/list_focus
//   QT_QPA_PLATFORM=offscreen QT_QUICK_BACKEND=software /tmp/list_focus
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <cassert>

#include "ui/controllers/listViewFocusController.h"

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    QQmlApplicationEngine engine;
    engine.loadData(R"(
        import QtQuick
        Window {
            visible: true
            width: 320
            height: 120
            ListView {
                objectName: "servers"
                anchors.fill: parent
                model: 12
                header: Item {
                    height: 60
                    Item {
                        objectName: "auto"
                        property bool isFocusable: true
                    }
                }
                delegate: Item {
                    id: group
                    required property int index
                    height: 60
                    width: 320
                    Repeater {
                        model: 1
                        Item {
                            objectName: "server" + group.index
                            property bool isFocusable: true
                        }
                    }
                }
            }
        }
    )");
    app.processEvents();
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
    assert(window);
    auto *list = window->findChild<QQuickItem *>("servers");
    assert(list);

    ListViewFocusController focus(list);
    focus.nextDelegate();
    focus.focusNextItem();
    assert(window->activeFocusItem() && window->activeFocusItem()->objectName() == "auto");
    for (int i = 0; i < 12; ++i) {
        focus.resetFocusChain();
        focus.nextDelegate();
        focus.focusNextItem();
        auto *row = window->activeFocusItem();
        assert(row && row->objectName() == QString("server%1").arg(i));
        const auto top = row->mapToItem(list, QPointF()).y();
        assert(top >= 0 && top + row->parentItem()->height() <= list->height());
    }

    // Entering the list from below must bring the last row into view, too.
    QMetaObject::invokeMethod(list, "positionViewAtBeginning");
    ListViewFocusController reverse(list);
    reverse.previousDelegate();
    reverse.focusPreviousItem();
    auto *last = window->activeFocusItem();
    assert(last && last->objectName() == "server11");
    assert(last->mapToItem(list, QPointF()).y() + last->parentItem()->height() <= list->height());
}
