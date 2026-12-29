#include "ChecksumsDialog.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDialog>
#include <QDirIterator>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QtConcurrentRun>

#include <array>
#include <optional>

namespace bs {
namespace {

struct Algorithm {
    const char* name;
    int hexLength;
    std::optional<QCryptographicHash::Algorithm> qt;
};

constexpr std::array algorithms{
    Algorithm{"CRC32", 8, std::nullopt},
    Algorithm{"MD5", 32, QCryptographicHash::Md5},
    Algorithm{"SHA-1", 40, QCryptographicHash::Sha1},
    Algorithm{"SHA-256", 64, QCryptographicHash::Sha256},
    Algorithm{"SHA-512", 128, QCryptographicHash::Sha512},
};

constexpr auto crcTable = [] {
    std::array<quint32, 256> table{};
    for (quint32 index = 0; index < table.size(); ++index) {
        quint32 crc = index;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0u);
        }
        table[index] = crc;
    }
    return table;
}();

struct Checksum {
    QString path;
    QString hash;
    QString error;
};

Checksum hashFile(const QString& path, const Algorithm& algorithm) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {path, {}, file.errorString()};
    if (algorithm.qt) {
        QCryptographicHash hash(*algorithm.qt);
        if (!hash.addData(&file)) return {path, {}, file.errorString()};
        return {path, QString::fromLatin1(hash.result().toHex()), {}};
    }

    quint32 crc = 0xffffffffu;
    QByteArray buffer(256 * 1024, Qt::Uninitialized);
    for (;;) {
        const auto count = file.read(buffer.data(), buffer.size());
        if (count < 0) return {path, {}, file.errorString()};
        if (!count) break;
        for (qint64 byte = 0; byte < count; ++byte) {
            const auto index = (crc ^ static_cast<unsigned char>(buffer[byte])) & 0xffu;
            crc = crcTable[index] ^ (crc >> 8);
        }
    }
    return {path, QStringLiteral("%1").arg(crc ^ 0xffffffffu, 8, 16, QLatin1Char('0')), {}};
}

class ChecksumsDialog final : public QDialog {
public:
    explicit ChecksumsDialog(QWidget* parent) : QDialog(parent) {
        setAttribute(Qt::WA_DeleteOnClose);
        setWindowTitle(tr("Checksums"));
        resize(820, 410);
        setAcceptDrops(true);
        auto* layout = new QVBoxLayout(this);
        auto* actions = new QHBoxLayout;
        layout->addLayout(actions);
        auto button = [this, actions](const QString& title, auto action) {
            auto* control = new QPushButton(title, this);
            actions->addWidget(control);
            connect(control, &QPushButton::clicked, this, action);
        };
        button(tr("Add Files…"), [this] { addPaths(QFileDialog::getOpenFileNames(this, tr("Add Files"))); });
        button(tr("Add Folder…"), [this] {
            const auto folder = QFileDialog::getExistingDirectory(this, tr("Add Folder"));
            if (!folder.isEmpty()) addPaths({folder});
        });
        algorithm_ = new QComboBox(this);
        algorithm_->setAccessibleName(tr("Checksum algorithm"));
        for (const auto& algorithm : algorithms) algorithm_->addItem(QString::fromLatin1(algorithm.name));
        algorithm_->setCurrentIndex(3);
        actions->addWidget(algorithm_);
        button(tr("Paste Expected Hash"), [this] { expected_->setText(QApplication::clipboard()->text().trimmed()); });
        expected_ = new QLineEdit(this);
        expected_->setPlaceholderText(tr("Expected hash"));
        expected_->setAccessibleName(tr("Expected hash"));
        layout->addWidget(expected_);
        table_ = new QTableWidget(0, 3, this);
        table_->setHorizontalHeaderLabels({tr("File"), tr("Checksum"), tr("Result")});
        table_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
        table_->setSelectionBehavior(QAbstractItemView::SelectRows);
        table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
        layout->addWidget(table_);
        status_ = new QLabel(this);
        layout->addWidget(status_);
        actions = new QHBoxLayout;
        layout->addLayout(actions);
        button(tr("Copy Selected"), [this] { copy(true); });
        button(tr("Copy All"), [this] { copy(false); });
        actions->addStretch();
        button(tr("Close"), [this] { close(); });

        connect(algorithm_, &QComboBox::currentIndexChanged, this, [this] { calculate(); });
        connect(expected_, &QLineEdit::textChanged, this, [this] {
            const auto expected = expectedHash();
            for (std::size_t index = 0; index < algorithms.size(); ++index) {
                if (expected.size() == algorithms[index].hexLength) {
                    algorithm_->setCurrentIndex(static_cast<int>(index));
                    break;
                }
            }
            compare();
        });
        connect(&watcher_, &QFutureWatcher<QList<Checksum>>::finished, this, [this] {
            running_ = false;
            if (runningRevision_ != revision_) {
                calculate();
                return;
            }
            const auto results = watcher_.result();
            table_->setRowCount(results.size());
            for (qsizetype row = 0; row < results.size(); ++row) {
                const auto& result = results[row];
                auto* path = new QTableWidgetItem(QFileInfo(result.path).fileName());
                path->setToolTip(result.path);
                table_->setItem(row, 0, path);
                table_->setItem(row, 1, new QTableWidgetItem(result.hash));
                auto* state = new QTableWidgetItem;
                state->setData(Qt::UserRole, result.error);
                table_->setItem(row, 2, state);
            }
            status_->setText(tr("%n file(s)", nullptr, results.size()));
            compare();
        });
    }

    void addPaths(const QStringList& paths) {
        for (const auto& path : paths) {
            const auto absolute = QFileInfo(path).absoluteFilePath();
            if (!paths_.contains(absolute)) paths_ << absolute;
        }
        if (!paths.isEmpty()) calculate();
    }

protected:
    void dragEnterEvent(QDragEnterEvent* event) override {
        if (event->mimeData()->hasUrls()) event->acceptProposedAction();
    }

    void dropEvent(QDropEvent* event) override {
        QStringList paths;
        for (const auto& url : event->mimeData()->urls()) {
            if (url.isLocalFile()) paths << url.toLocalFile();
        }
        if (paths.isEmpty()) return;
        addPaths(paths);
        event->acceptProposedAction();
    }

private:
    QString expectedHash() const {
        static const QRegularExpression digest(QStringLiteral("^([a-fA-F0-9]+)(?:\\s|$)"));
        return digest.match(expected_->text().trimmed()).captured(1).toLower();
    }

    void calculate() {
        ++revision_;
        if (running_) return;
        running_ = true;
        runningRevision_ = revision_;
        table_->setRowCount(0);
        status_->setText(tr("Calculating…"));
        const auto algorithm = algorithms[algorithm_->currentIndex()];
        watcher_.setFuture(QtConcurrent::run([paths = paths_, algorithm] {
            QList<Checksum> results;
            QSet<QString> seen;
            auto add = [&](const QString& path) {
                const auto clean = QDir::cleanPath(path);
                if (seen.contains(clean)) return;
                seen.insert(clean);
                results << hashFile(clean, algorithm);
            };
            for (const auto& path : paths) {
                if (!QFileInfo(path).isDir()) {
                    add(path);
                    continue;
                }
                QDirIterator files(path, QDir::Files | QDir::Hidden | QDir::System | QDir::NoSymLinks,
                                   QDirIterator::Subdirectories);
                while (files.hasNext()) add(files.next());
            }
            return results;
        }));
    }

    void compare() {
        const auto expected = expectedHash();
        const bool valid = expected.size() == algorithms[algorithm_->currentIndex()].hexLength;
        for (int row = 0; row < table_->rowCount(); ++row) {
            auto* state = table_->item(row, 2);
            const auto error = state->data(Qt::UserRole).toString();
            const bool matches = table_->item(row, 1)->text() == expected;
            state->setText(!error.isEmpty() ? tr("Error") : !valid ? QString()
                           : matches ? tr("✓ Match") : tr("✗ Mismatch"));
            state->setToolTip(error);
        }
    }

    void copy(bool selected) const {
        QStringList text;
        for (int row = 0; row < table_->rowCount(); ++row) {
            const auto* file = table_->item(row, 0);
            const auto hash = table_->item(row, 1)->text();
            if ((!selected || file->isSelected()) && !hash.isEmpty()) {
                text << hash + QStringLiteral("  ") + file->toolTip();
            }
        }
        if (!text.isEmpty()) QApplication::clipboard()->setText(text.join('\n'));
    }

    QStringList paths_;
    QFutureWatcher<QList<Checksum>> watcher_;
    QComboBox* algorithm_ = nullptr;
    QLineEdit* expected_ = nullptr;
    QTableWidget* table_ = nullptr;
    QLabel* status_ = nullptr;
    bool running_ = false;
    int revision_ = 0;
    int runningRevision_ = 0;
};

} // namespace

void showChecksums(QWidget* parent, const QStringList& paths) {
    auto* dialog = new ChecksumsDialog(parent);
    dialog->addPaths(paths);
    dialog->show();
}

} // namespace bs
