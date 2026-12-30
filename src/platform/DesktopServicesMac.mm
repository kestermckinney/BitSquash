#include "DesktopServices.h"
#include "FinderProgressProtocol.h"

#include <QString>
#include <QWidget>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QMessageBox>
#include <QPointer>
#include <QSettings>
#include <QVBoxLayout>

#import <AppKit/AppKit.h>
#import <CoreSpotlight/CoreSpotlight.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

namespace bs {
namespace {

NSURL* fileUrl(const QString& path) {
    return [NSURL fileURLWithPath:path.toNSString()];
}

} // namespace

void setDockIconVisible(bool visible) {
    const auto policy = visible ? NSApplicationActivationPolicyRegular : NSApplicationActivationPolicyAccessory;
    if (NSApp.activationPolicy != policy) [NSApp setActivationPolicy:policy];
}

void revealInFileManager(const QString& path) {
    [[NSWorkspace sharedWorkspace] activateFileViewerSelectingURLs:@[fileUrl(path)]];
}

void shareFile(QWidget* parent, const QString& path) {
    auto* view = (__bridge NSView*)reinterpret_cast<void*>(parent->winId());
    static NSSharingServicePicker* picker;
    picker = [[NSSharingServicePicker alloc] initWithItems:@[fileUrl(path)]];
    [picker showRelativeToRect:view.bounds ofView:view preferredEdge:NSRectEdgeMinY];
}

void manageArchiveTypes(QWidget* parent) {
    if (@available(macOS 12, *)) {
        QDialog dialog(parent);
        dialog.setWindowTitle(QObject::tr("Default Archive Types"));
        auto* layout = new QVBoxLayout(&dialog);
        auto* description = new QLabel(QObject::tr("Choose which formats macOS opens in BitSquash by default."), &dialog);
        description->setWordWrap(true);
        layout->addWidget(description);
        auto* workspace = NSWorkspace.sharedWorkspace;
        auto* app = NSBundle.mainBundle.bundleURL;
        QList<QCheckBox*> choices;
        QStringList extensions;
        for (NSString* ext in @[@"zip", @"7z", @"rar", @"tar", @"tgz", @"tbz", @"txz", @"cpio", @"xar", @"iso", @"cab"]) {
            auto* type = [UTType typeWithFilenameExtension:ext];
            if (!type) continue;
            auto* current = [workspace URLForApplicationToOpenContentType:type];
            const auto key = QStringLiteral("previous-handler/") + QString::fromNSString(ext);
            const bool selected = [current.URLByResolvingSymlinksInPath isEqual:app.URLByResolvingSymlinksInPath];
            auto* box = new QCheckBox(QString('.' + QString::fromNSString(ext)), &dialog);
            box->setChecked(selected);
            box->setProperty("original", selected);
            if (selected && !QSettings().contains(key)) box->setEnabled(false);
            choices << box;
            extensions << QString::fromNSString(ext);
            layout->addWidget(box);
        }
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
        QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        layout->addWidget(buttons);
        if (dialog.exec() != QDialog::Accepted) return;
        const QPointer<QWidget> owner(parent);
        for (int index = 0; index < choices.size(); ++index) {
            const bool selected = choices[index]->isChecked();
            if (selected == choices[index]->property("original").toBool()) continue;
            const auto extension = extensions[index];
            const auto key = QStringLiteral("previous-handler/") + extension;
            auto* type = [UTType typeWithFilenameExtension:extension.toNSString()];
            auto* current = [workspace URLForApplicationToOpenContentType:type];
            auto* destination = selected ? app : fileUrl(QSettings().value(key).toString());
            if (!destination || (!selected && QSettings().value(key).toString().isEmpty())) continue;
            [workspace setDefaultApplicationAtURL:destination toOpenContentType:type completionHandler:^(NSError* error) {
                if (!error) {
                    QSettings settings;
                    if (selected && current) settings.setValue(key, QString::fromNSString(current.path));
                    else if (!selected) settings.remove(key);
                } else if (owner) {
                    const auto message = QString::fromNSString(error.localizedDescription);
                    QMetaObject::invokeMethod(owner, [owner, message] {
                        if (owner) QMessageBox::warning(owner, QObject::tr("Archive Types"), message);
                    }, Qt::QueuedConnection);
                }
            }];
        }
    } else {
        QMessageBox::information(parent, QObject::tr("Archive Types"),
                                 QObject::tr("Choose the default archive app under Open With in Finder’s Get Info window."));
    }
}

void notifyFinderSettings() {
    QSettings().sync();
    [[NSDistributedNotificationCenter defaultCenter] postNotificationName:finderSettingsNotification
        object:nil userInfo:nil deliverImmediately:YES];
}

void publishFinderProgress(const QString& path, int progress) {
    if (path.isEmpty()) return;
    [[NSDistributedNotificationCenter defaultCenter] postNotificationName:finderProgressNotification
        object:finderFileIdentifier(path.toNSString()) userInfo:@{@"progress": @(progress)} deliverImmediately:YES];
}

void openExtensionSettings() {
    auto* url = [NSURL URLWithString:@"x-apple.systempreferences:com.apple.LoginItems-Settings.extension"];
    [NSWorkspace.sharedWorkspace openURL:url];
}

void indexArchiveForSearch(const QString& path, const QStringList& entries, const QString& comment) {
    if (!CSSearchableIndex.isIndexingAvailable) return;
    const auto file = fileUrl(path);
    auto* attributes = [[CSSearchableItemAttributeSet alloc] initWithContentType:UTTypeArchive];
    attributes.contentURL = file;
    attributes.title = file.lastPathComponent;
    attributes.displayName = file.lastPathComponent;
    attributes.path = file.path;
    attributes.contentDescription = comment.left(4000).toNSString();
    const auto keywords = [NSMutableArray<NSString*> array];
    for (const auto& entry : entries) [keywords addObject:entry.toNSString()];
    attributes.keywords = keywords;
    auto* item = [[CSSearchableItem alloc] initWithUniqueIdentifier:file.absoluteString
                                                  domainIdentifier:@"org.bitsquash.BitSquash.archives"
                                                      attributeSet:attributes];
    [[CSSearchableIndex defaultSearchableIndex] indexSearchableItems:@[item] completionHandler:nil];
}

void removeArchiveFromSearch(const QString& path) {
    [[CSSearchableIndex defaultSearchableIndex] deleteSearchableItemsWithIdentifiers:@[fileUrl(path).absoluteString]
                                                                  completionHandler:nil];
}

qint64 fileClipboardChangeCount() {
    return NSPasteboard.generalPasteboard.changeCount;
}

QStringList readFilesFromClipboard() {
    QStringList paths;
    NSArray<NSURL*>* files = [NSPasteboard.generalPasteboard readObjectsForClasses:@[NSURL.class]
        options:@{NSPasteboardURLReadingFileURLsOnlyKey:@YES}];
    for (NSURL* file in files) {
        if (file.isFileURL) paths << QString::fromNSString(file.path);
    }
    return paths;
}

} // namespace bs
