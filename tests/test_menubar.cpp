#include <QtTest>
#include <QMenuBar>
#include <QMenu>
#include <QToolBar>
#include <QToolButton>
#include <QSignalSpy>

#include "app/MainWindow.h"

class MenuBarClickTest : public QObject
{
    Q_OBJECT

private slots:
    void fileAndEditOpenOnFirstClick();
};

void MenuBarClickTest::fileAndEditOpenOnFirstClick()
{
    MainWindow window;
    window.resize(1040, 700);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();

    QMenuBar *bar = window.menuBar();
    QVERIFY(bar);
    QVERIFY(bar->isVisible());

    // Find "Archivo" and "Editar" actions on the menu bar.
    QAction *fileAction = nullptr;
    QAction *editAction = nullptr;
    const QList<QAction *> actions = bar->actions();
    for (QAction *a : actions) {
        const QString t = a->text().toLower();
        if (t.contains(QStringLiteral("archivo")) || t.contains(QStringLiteral("file")))
            fileAction = a;
        if (t.contains(QStringLiteral("editar")) || t.contains(QStringLiteral("edit")))
            editAction = a;
    }
    QVERIFY2(fileAction, "No se encontró la acción de menú Archivo");
    QVERIFY2(editAction, "No se encontró la acción de menú Editar");
    QVERIFY(fileAction->menu());
    QVERIFY(editAction->menu());

    // --- File menu: first click opens it ---
    const QRect fileRect = bar->actionGeometry(fileAction);
    QVERIFY2(fileRect.width() > 0 && fileRect.height() > 0, "Geometría de Archivo vacía");
    QSignalSpy fileSpy(fileAction->menu(), &QMenu::aboutToShow);
    QTest::mouseClick(bar, Qt::LeftButton, Qt::NoModifier, fileRect.center());
    QCoreApplication::processEvents();
    QCOMPARE(fileSpy.count(), 1);
    QVERIFY2(fileAction->menu()->isVisible(), "El menú Archivo no se abrió al primer clic");
    fileAction->menu()->hide();
    QCoreApplication::processEvents();

    // --- Edit menu: first click opens it ---
    const QRect editRect = bar->actionGeometry(editAction);
    QVERIFY2(editRect.width() > 0 && editRect.height() > 0, "Geometría de Editar vacía");
    QSignalSpy editSpy(editAction->menu(), &QMenu::aboutToShow);
    QTest::mouseClick(bar, Qt::LeftButton, Qt::NoModifier, editRect.center());
    QCoreApplication::processEvents();
    QCOMPARE(editSpy.count(), 1);
    QVERIFY2(editAction->menu()->isVisible(), "El menú Editar no se abrió al primer clic");
    editAction->menu()->hide();
    QCoreApplication::processEvents();
}

QTEST_MAIN(MenuBarClickTest)
#include "test_menubar.moc"
