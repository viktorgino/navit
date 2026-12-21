import QtQuick 2.2
import org.navitproject.graphics_qt5 1.0

Rectangle {
    id: container

    function hideMainMenu() {
        mainMenu.source = '';
        mainMenu.state = 'default';
    }

    width: 800
    height: 480
    color: "black"

    Connections {
        target: backend
        onHideMenu: {
            hideMainMenu();
        }
        onDisplayMenu: {
            mainMenu.submenu = source;
            mainMenu.state = 'visible';
            console.log("showing menu with submenu " + mainMenu.submenu);
            mainMenu.source = ''; // Needed when switching submenus from the code to refresh the menu
            mainMenu.source = "menu.qml";
        }
    }

    QNavitQuick {
        id: navit1

        width: parent.width
        height: parent.height
        // focus: true
        opacity: 0
        Component.onCompleted: {
            console.log(width + "x" + height);
            navit1.setGraphicContext(graphics_qt5_context);
            navit1.opacity = 1;
        }

        Behavior on opacity {
            NumberAnimation {
                id: opacityAnimation

                duration: 1000
                alwaysRunToEnd: true
            }

        }

    }

    Loader {
        id: mainMenu

        property string submenu

        width: parent.width
        height: parent.height
        x: parent.width
        opacity: 0
        states: [
            State {
                name: "visible"

                PropertyChanges {
                    target: mainMenu
                    x: 0
                    opacity: 1
                }

            }
        ]
        transitions: [
            Transition {
                onRunningChanged: {
                    if ((mainMenu.opacity == 0) && (!running)) {
                        backend.resize(navit1.width, navit1.height);
                        console.log("transition done, hiding menu window size " + navit1.width + " x " + navit1.height);
                    }
                }

                NumberAnimation {
                    properties: "x,y,opacity"
                    duration: 200
                }

            }
        ]
    }

}
