#include "data_dir.hpp"
#include "main_window.hpp"

#include <QApplication>
#include <QDesktopServices>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QStyleFactory>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>

#include <cassert>

class Browser final : public QObject {
    Q_OBJECT
public:
    QUrl opened;
public slots:
    void open(const QUrl& url) { opened = url; }
};

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    app.setStyle(QStyleFactory::create("Fusion"));
    app.setOrganizationName("Bh3_Scanner_test");
    app.setApplicationName("Bh3_Scanner_test");
    app.setApplicationVersion(BH3_VERSION);
    QTemporaryDir dir(app.applicationDirPath() + "/settings-tests-XXXXXX");
    assert(dir.isValid());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, dir.path());
    const scanner::data_dir::Result data{scanner::data_dir::Source::EnvOverride,
                                         dir.path().toStdString(), {}};
    Browser browser;
    QDesktopServices::setUrlHandler("https", &browser, "open");
    MainWindow window(data);
    const auto* log = window.findChild<QPlainTextEdit*>();
    assert(log && !log->toPlainText().contains(dir.path()));
    window.showPage(2);
    window.show();
    auto* scroll = window.findChild<QScrollArea*>();
    assert(scroll);
    for (const QSize size : {window.minimumSize(), QSize(1080, 760)}) {
        window.resize(size);
        app.processEvents();
        scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
        app.processEvents();
        auto* version = scroll->findChild<QLabel*>("Chip");
        assert(version && version->text() == "v" + app.applicationVersion());
        auto* card = version->parentWidget();
        assert(card->findChild<QLabel*>("CardTitle")->text() == QStringLiteral("关于"));
        auto* link = card->findChild<QPushButton*>("Link");
        assert(link && link->isVisible());
        const QRect bounds(link->mapTo(scroll->viewport(), QPoint()), link->size());
        assert(scroll->viewport()->rect().contains(bounds));
        assert(link->width() >= link->sizeHint().width());
        assert(browser.opened.isEmpty());
        link->click();
        assert(browser.opened == QUrl("https://github.com/CoffeeRong/Bh3_Scanner"));
        browser.opened.clear();
    }
    QDesktopServices::unsetUrlHandler("https");
    if (argc == 2) assert(window.grab().save(QString::fromLocal8Bit(argv[1])));

    // Lock a synthetic vault across a removal attempt. Neither the table nor the
    // on-disk account should change when the atomic replacement is rejected.
    const auto path = scanner::data_dir::pathFromUtf8(data.directory) / L"accounts.dat";
    scanner::account::Store store(path);
    std::string error;
    scanner::account::Account account;
    account.id = "11111111-2222-3333-4444-555555555555";
    account.uid = "10001";
    account.mid = "test-mid";
    account.stoken = "synthetic-test-token";
    assert(store.save({account}, error));
    MainWindow accounts(data);
    accounts.showPage(1);
    accounts.show();
    auto* table = accounts.findChild<QTableWidget*>();
    assert(table && table->rowCount() == 1);
    auto* remove = accounts.findChild<QPushButton*>("Danger");
    assert(remove && remove->isEnabled());
    const HANDLE lock = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    assert(lock != INVALID_HANDLE_VALUE);
    bool warned = false;
    QTimer::singleShot(0, &accounts, [&] {
        auto* question = qobject_cast<QMessageBox*>(app.activeModalWidget());
        assert(question);
        question->button(QMessageBox::Yes)->click();
        QTimer::singleShot(0, &accounts, [&] {
            auto* warning = qobject_cast<QMessageBox*>(app.activeModalWidget());
            assert(warning && warning->icon() == QMessageBox::Warning);
            warned = true;
            warning->accept();
        });
    });
    remove->click();
    assert(CloseHandle(lock));
    assert(warned && table->rowCount() == 1 && table->currentRow() == 0);
    assert(store.load().accounts.size() == 1);
    // Force a refresh from the in-memory list too.
    table->cellDoubleClicked(0, 0);
    assert(table->rowCount() == 1);
}

#include "settings_tests.moc"
