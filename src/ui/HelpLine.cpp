#include "HelpLine.h"

#include <QAbstractButton>
#include <QApplication>
#include <QBoxLayout>
#include <QCheckBox>
#include <QColorDialog>
#include <QDialog>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHash>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QRadioButton>
#include <QStatusBar>
#include <QStatusTipEvent>

#include <algorithm>
#include <utility>

namespace bs {
namespace {

using Texts = QHash<QString, const char*>;

const Texts& commandTexts() {
    static const Texts texts{
        // File
        {"new", QT_TR_NOOP("Create an archive from files and folders you choose.")},
        {"open", QT_TR_NOOP("Open an archive to see and change its contents.")},
        {"open-recent", QT_TR_NOOP("Open one of the last ten archives again.")},
        {"batch-extract", QT_TR_NOOP("Choose several archives and extract them one after another in the queue.")},
        {"batch-compress", QT_TR_NOOP("Choose several files and compress each one to its own ZIP in the queue.")},
        {"vault", QT_TR_NOOP("See, edit or remove the archive passwords you saved.")},
        {"change-password", QT_TR_NOOP("Give the open encrypted ZIP a new password.")},
        {"close-archive", QT_TR_NOOP("Close the open archive and keep the window.")},
        {"close-window", QT_TR_NOOP("Close this window.")},
        {"quit", QT_TR_NOOP("Close BitSquash and remove its notification area icon.")},
        {"save", QT_TR_NOOP("Write your changes to the archive file.")},
        {"save-as", QT_TR_NOOP("Save the archive under a new name or in another folder.")},
        {"save-with-preset", QT_TR_NOOP("Create an archive with settings you saved earlier.")},
        {"named-save-presets", QT_TR_NOOP("Create an archive with one of your save presets.")},
        {"named-extract-presets", QT_TR_NOOP("Extract the open archive with one of your extract presets.")},
        {"new-zip", QT_TR_NOOP("Create a ZIP that opens on any computer.")},
        {"new-encrypted-zip", QT_TR_NOOP("Create a ZIP that needs a password to open.")},
        {"save-presets", QT_TR_NOOP("Change, add or remove your sets of save options.")},
        {"extract-to", QT_TR_NOOP("Extract the open archive to a folder or with a preset.")},
        {"extract-next", QT_TR_NOOP("Extract to the folder that holds the archive.")},
        {"extract-desktop", QT_TR_NOOP("Extract to your Desktop.")},
        {"extract-downloads", QT_TR_NOOP("Extract to your Downloads folder.")},
        {"extract-favorites", QT_TR_NOOP("Extract to one of your favorite folders.")},
        {"extract", QT_TR_NOOP("Choose where and how to extract the archive or the selected items.")},
        {"extract-preset", QT_TR_NOOP("Extract next to the archive, with an extra folder when it holds several items.")},
        {"extract-presets", QT_TR_NOOP("Change, add or remove your sets of extract options.")},
        {"test", QT_TR_NOOP("Check that every file in the archive can be read without errors.")},
        {"move", QT_TR_NOOP("Move or rename the archive file itself.")},
        {"move-desktop", QT_TR_NOOP("Move the archive file to your Desktop.")},
        {"move-folder", QT_TR_NOOP("Move the archive file to a folder you choose.")},
        {"move-favorites", QT_TR_NOOP("Move the archive file to one of your favorite folders.")},
        {"trash", QT_TR_NOOP("Move the archive file to the Trash.")},
        {"rename-archive", QT_TR_NOOP("Give the archive file a new name.")},
        {"new-folder", QT_TR_NOOP("Add an empty folder to the archive.")},
        {"add-files", QT_TR_NOOP("Add files to the archive, or start a new archive with them.")},
        {"add-folder", QT_TR_NOOP("Add a folder and its contents to the archive.")},
        {"collect", QT_TR_NOOP("Add the files you copied in Finder to the archive.")},
        {"collect-mode", QT_TR_NOOP("Turn on or off adding every file you copy in Finder to the archive.")},
        {"direct", QT_TR_NOOP("Turn on or off writing each change to the archive at once, without saving.")},
        {"settings", QT_TR_NOOP("Change how BitSquash works.")},
        // Edit
        {"undo", QT_TR_NOOP("Take back the last change to the archive.")},
        {"redo", QT_TR_NOOP("Repeat the change you took back.")},
        {"cut", QT_TR_NOOP("Mark the selected items so that Paste moves them to another folder.")},
        {"copy", QT_TR_NOOP("Copy the paths of the selected items as text.")},
        {"paste", QT_TR_NOOP("Move the cut items here, or add the files you copied in Finder.")},
        {"select-all", QT_TR_NOOP("Select every item in the archive.")},
        {"rename-entry", QT_TR_NOOP("Give the selected item a new name.")},
        {"delete-menu", QT_TR_NOOP("Delete selected items, Mac-only files, empty folders or filter matches.")},
        {"delete", QT_TR_NOOP("Remove the selected items from the archive.")},
        {"delete-filter", QT_TR_NOOP("Remove all items that match a filter. You review them first.")},
        {"filters", QT_TR_NOOP("Edit the filters that choose which files to keep or leave out.")},
        {"delete-mac", QT_TR_NOOP("Remove files that only a Mac uses, such as .DS_Store.")},
        {"delete-empty", QT_TR_NOOP("Remove folders that contain nothing.")},
        {"search", QT_TR_NOOP("Find items in the archive by name.")},
        // View
        {"view-menu", QT_TR_NOOP("Open or preview the selected item, or see image files as a slideshow.")},
        {"view:flat", QT_TR_NOOP("Show all files in one list, with their full paths.")},
        {"view:outline", QT_TR_NOOP("Show folders that you can open in place.")},
        {"view:columns", QT_TR_NOOP("Show each folder in its own column.")},
        {"view:icons", QT_TR_NOOP("Show items as icons, with small previews of images.")},
        {"file-rules", QT_TR_NOOP("Choose what a double-click on each type of file does.")},
        {"favorites", QT_TR_NOOP("Choose the folders in the sidebar and in the Extract and Move menus.")},
        {"sidebar", QT_TR_NOOP("Show or hide the sidebar with favorite folders and recent archives.")},
        {"inspector", QT_TR_NOOP("Show or hide details and a preview of the selected item.")},
        {"hidden", QT_TR_NOOP("Show or hide files whose names start with a dot.")},
        {"flat-folders", QT_TR_NOOP("Show or hide folders in the flat list.")},
        {"path-bar", QT_TR_NOOP("Show or hide the path of the selected item above the list.")},
        {"zoom-in", QT_TR_NOOP("Make icons and text larger.")},
        {"zoom-out", QT_TR_NOOP("Make icons and text smaller.")},
        {"preview-item", QT_TR_NOOP("See the selected item without extracting it.")},
        {"open-item", QT_TR_NOOP("Open the selected item in its usual app.")},
        {"slideshow", QT_TR_NOOP("Show the images in the archive one after another.")},
        {"archive-comment", QT_TR_NOOP("Read or change the comment stored in the archive.")},
        {"hashes", QT_TR_NOOP("Calculate a hash of the archive file to check that a copy is identical.")},
        {"checksums", QT_TR_NOOP("Calculate and compare checksums of any files on your Mac.")},
        {"entry-checksum", QT_TR_NOOP("Calculate a checksum of the selected file in the archive.")},
        {"share", QT_TR_NOOP("Send the archive by Mail, Messages, AirDrop or another app.")},
        // Window and help
        {"drop-bar", QT_TR_NOOP("Open a small window where you can drop files on your starred presets.")},
        {"queue", QT_TR_NOOP("See, pause or cancel running and waiting jobs.")},
        {"transcript", QT_TR_NOOP("Read the log of what BitSquash did.")},
        {"minimize", QT_TR_NOOP("Move this window to the Dock.")},
        {"next-pane", QT_TR_NOOP("Move the keyboard focus to the next part of the window.")},
        {"previous-pane", QT_TR_NOOP("Move the keyboard focus to the previous part of the window.")},
        {"help", QT_TR_NOOP("Read how to do things with BitSquash, step by step.")},
        {"welcome", QT_TR_NOOP("Show the first-launch choices again.")},
        {"archive-types", QT_TR_NOOP("Choose which archive formats open in BitSquash.")},
        {"install-cli", QT_TR_NOOP("Add the bitsquash command to Terminal.")},
        {"remove-cli", QT_TR_NOOP("Remove the bitsquash command from Terminal.")},
        {"support-folder", QT_TR_NOOP("Open the folder where BitSquash keeps its logs and password vault.")},
        {"settings-file", QT_TR_NOOP("Show the file with your BitSquash settings in Finder.")},
        {"check-updates", QT_TR_NOOP("Look for a newer version of BitSquash.")},
        {"about", QT_TR_NOOP("Show the version of BitSquash.")},
        {"show-window", QT_TR_NOOP("Show or hide the main window.")},
        {"show-drop-bar", QT_TR_NOOP("Show or hide the Drop Bar.")},
        // Parts of the archive view
        {"navigate:back", QT_TR_NOOP("Go back to the item you selected before.")},
        {"navigate:forward", QT_TR_NOOP("Go forward to the item you selected next.")},
        {"sort", QT_TR_NOOP("Sort the list by this column. Click again to reverse the order.")},
        {"column", QT_TR_NOOP("Show or hide this column.")},
        {"tog", QT_TR_NOOP("Show or hide the contents of this folder.")},
        {"sel", QT_TR_NOOP("Click to select, double-click to open, or drag to Finder to extract.")},
        {"favorite-folder", QT_TR_NOOP("Show or hide the archives in this favorite folder.")},
        {"cancel-job", QT_TR_NOOP("Stop the current job. Files that are already extracted stay.")},
        {"tabs", QT_TR_NOOP("Click a tab to switch to that archive, or its close button to close it.")},
        // Settings
        {"settings/tab", QT_TR_NOOP("Show this group of settings.")},
        {"settings/preset", QT_TR_NOOP("Select this preset to see and change its options.")},
        {"settings/folder", QT_TR_NOOP("Select this folder.")},
        {"settings/choose-folder", QT_TR_NOOP("Choose the folder this preset uses.")},
        {"settings/Show on Drop Bar", QT_TR_NOOP("Show or hide this preset on the Drop Bar.")},
        {"settings/Preset actions", QT_TR_NOOP("Duplicate, export or import presets, or restore the built-in ones.")},
        {"settings/Password actions", QT_TR_NOOP("Manage your saved passwords or delete the whole vault.")},
        {"settings/Restore defaults", QT_TR_NOOP("Set the options on this page back to their original values.")},
        {"settings/Choose…", QT_TR_NOOP("Choose the folder for temporary files.")},
        {"settings/Change master password…", QT_TR_NOOP("Change the password that protects your saved passwords.")},
        {"settings/Lock vault", QT_TR_NOOP("Lock the vault now. You need the master password to open it again.")},
        {"settings/prefs-save-presets/+", QT_TR_NOOP("Add a new preset.")},
        {"settings/prefs-save-presets/−", QT_TR_NOOP("Remove the selected preset.")},
        {"settings/prefs-extract-presets/+", QT_TR_NOOP("Add a new preset.")},
        {"settings/prefs-extract-presets/−", QT_TR_NOOP("Remove the selected preset.")},
        {"settings/prefs-explorer/show-presets", QT_TR_NOOP("Show saved compression and extraction presets in the Windows 11 context menu.")},
        {"settings/prefs-explorer/show-extra-actions", QT_TR_NOOP("Show archive testing and checksum commands in the Windows 11 context menu.")},
        {"settings/prefs-finder/+", QT_TR_NOOP("Add a folder where the Finder menu appears.")},
        {"settings/prefs-finder/−", QT_TR_NOOP("Remove the selected folder from the list.")},
    };
    return texts;
}

const Texts& buttonTexts() {
    static const Texts texts{
        // Found in many dialogs. A key with a window title comes first.
        {"OK", QT_TR_NOOP("Accept your choices and continue.")},
        {"Cancel", QT_TR_NOOP("Close without making changes.")},
        {"Close", QT_TR_NOOP("Close this window.")},
        {"Help", QT_TR_NOOP("Read how this window works.")},
        {"Continue", QT_TR_NOOP("Go on to choose the format and where to save the archive.")},
        {"Done", QT_TR_NOOP("Keep your choices and close.")},
        {"Save", QT_TR_NOOP("Save your changes.")},
        {"Extract", QT_TR_NOOP("Start extracting with these options.")},
        {"Choose", QT_TR_NOOP("Choose a file or folder on your Mac.")},
        {"Add Files", QT_TR_NOOP("Choose files to add to the list.")},
        {"Add Folder", QT_TR_NOOP("Choose a folder to add to the list.")},
        {"Remove", QT_TR_NOOP("Take the selected items off the list. The files stay on your Mac.")},
        {"Save Preset", QT_TR_NOOP("Keep these options as a preset for later.")},
        {"Suggest Password", QT_TR_NOOP("Fill in a strong password for you.")},
        {"Use Saved Password", QT_TR_NOOP("Fill in the password that the vault keeps for this archive.")},
        // Message boxes
        {"Skip", QT_TR_NOOP("Leave this item out and continue.")},
        {"Keep Both", QT_TR_NOOP("Keep the existing item and give the new one another name.")},
        {"Replace", QT_TR_NOOP("Replace the existing item with the new one.")},
        {"Merge", QT_TR_NOOP("Combine the contents of both folders.")},
        {"Merge, Keeping Existing Files", QT_TR_NOOP("Combine the folders and never replace a file that is already there.")},
        {"Keep Newer", QT_TR_NOOP("Combine the folders and keep the newer version of each file.")},
        {"Skip Folder", QT_TR_NOOP("Leave this folder out and continue.")},
        {"Update Archive", QT_TR_NOOP("Put the edited file back into the archive.")},
        {"Skip Once", QT_TR_NOOP("Leave the archive as it is this time.")},
        {"Stop Asking for This File", QT_TR_NOOP("Never offer to update this file again.")},
        {"Open Release Page", QT_TR_NOOP("Read about the new version in your browser.")},
        {"Delete All Passwords", QT_TR_NOOP("Delete the vault for good. This cannot be undone.")},
        {"Choose File", QT_TR_NOOP("Choose your own list of words.")},
        {"Use System Dictionary", QT_TR_NOOP("Use the words that come with macOS.")},
        // Operations queue
        {"Operations Queue/Extract", QT_TR_NOOP("Choose archives and add them to the queue for extraction.")},
        {"Operations Queue/Compress", QT_TR_NOOP("Choose files and compress each one to its own ZIP.")},
        {"Operations Queue/Test", QT_TR_NOOP("Choose archives and check them for damage.")},
        {"Pause", QT_TR_NOOP("Pause the selected job. You can resume it later.")},
        {"Resume", QT_TR_NOOP("Continue the paused job.")},
        {"Cancel Job", QT_TR_NOOP("Stop the selected job.")},
        {"Enter Password", QT_TR_NOOP("Type the password that the selected job needs.")},
        {"Show Result", QT_TR_NOOP("Show the output of the selected job in Finder.")},
        {"View Error", QT_TR_NOOP("Read why the selected job failed.")},
        // Password vault
        {"Lock Vault", QT_TR_NOOP("Lock the vault now. You need the master password to open it again.")},
        {"Master Password", QT_TR_NOOP("Change the password that protects your saved passwords.")},
        {"Remove Password", QT_TR_NOOP("Delete the saved password of the selected archive.")},
        {"Edit as Text", QT_TR_NOOP("See and change all saved passwords as plain text.")},
        {"Word List", QT_TR_NOOP("Choose the words used for suggested passwords.")},
        // Filters and rules
        {"Add Rule", QT_TR_NOOP("Add a condition to this filter.")},
        {"Add Group", QT_TR_NOOP("Add a group of conditions that belong together.")},
        {"Remove Rule", QT_TR_NOOP("Remove the selected condition.")},
        {"Save Filter", QT_TR_NOOP("Keep this filter under a name.")},
        {"Duplicate", QT_TR_NOOP("Make a copy of this filter.")},
        {"Delete Saved Filter", QT_TR_NOOP("Delete this filter.")},
        {"Review Matches", QT_TR_NOOP("See the matching items before they are deleted.")},
        {"Archive File Rules/Add Rule", QT_TR_NOOP("Add a rule for what a double-click on a file type does.")},
        {"Archive File Rules/Remove Rule", QT_TR_NOOP("Remove the selected rule.")},
        // Favorite folders
        {"Favorite Folders/Add Folder", QT_TR_NOOP("Add a folder to your favorites.")},
        {"Favorite Folders/Remove", QT_TR_NOOP("Take the selected folder off your favorites. The folder stays on your Mac.")},
        {"Restore Defaults", QT_TR_NOOP("Go back to the original list.")},
        // Checksums
        {"Paste Expected Hash", QT_TR_NOOP("Paste the hash you want to compare with.")},
        {"Copy Selected", QT_TR_NOOP("Copy the checksums of the selected files.")},
        {"Copy All", QT_TR_NOOP("Copy the checksums of all files.")},
        // Slideshow
        {"Previous", QT_TR_NOOP("Show the previous image.")},
        {"Next", QT_TR_NOOP("Show the next image.")},
        {"Zoom Out", QT_TR_NOOP("Make the image smaller.")},
        {"Zoom In", QT_TR_NOOP("Make the image larger.")},
        {"Actual Size", QT_TR_NOOP("Show the image at its full size.")},
        {"Fit", QT_TR_NOOP("Fit the whole image in the window.")},
        // Transcript
        {"Show in Finder", QT_TR_NOOP("Show the selected log file in Finder.")},
        {"Move Log to Trash", QT_TR_NOOP("Move the selected log file to the Trash.")},
        {"Clear Old Logs", QT_TR_NOOP("Delete the logs of earlier sessions.")},
        // Welcome, Drop Bar and preview
        {"Choose Default Archive Types", QT_TR_NOOP("Choose which archive formats open in BitSquash.")},
        {"Enable Finder and Quick Look Extensions", QT_TR_NOOP("Open System Settings, where you can turn the extensions on.")},
        {"Get Started", QT_TR_NOOP("Close this window and start using BitSquash.")},
        {"New Archive", QT_TR_NOOP("Click, or drop files here, to create an archive.")},
        {"Test Archives", QT_TR_NOOP("Click, or drop archives here, to check them for damage.")},
        {"Open in Default App", QT_TR_NOOP("Open this item in its usual app.")},
    };
    return texts;
}

QString translated(const char* text) { return QCoreApplication::translate("bs::HelpLine", text); }

bool explains(const QAbstractButton* button) {
    return !qobject_cast<const QCheckBox*>(button) && !qobject_cast<const QRadioButton*>(button);
}

QString helpFor(const QAbstractButton* button) {
    if (!button->statusTip().isEmpty()) return button->statusTip();
    return explains(button) ? buttonHelp(button->window()->windowTitle(), button->text()) : QString();
}

// System panels and short questions keep their layout. Their help goes to the main window.
bool ownsHelp(const QDialog* dialog) {
    return !qobject_cast<const QMessageBox*>(dialog) && !qobject_cast<const QFileDialog*>(dialog) &&
           !qobject_cast<const QInputDialog*>(dialog) && !qobject_cast<const QColorDialog*>(dialog);
}

QLabel* helpLabel(const QWidget* window) {
    return window->findChild<QLabel*>(QStringLiteral("helpLine"), Qt::FindDirectChildrenOnly);
}

} // namespace

QString helpText(const QString& key) {
    if (const auto* text = commandTexts().value(key)) return translated(text);
    const auto name = key.section(':', 0, 0);
    const auto value = key.section(':', 1);
    if (!value.isEmpty() && name == "recent") return HelpLine::tr("Open %1").arg(value);
    if (!value.isEmpty() && name == "save-preset") return HelpLine::tr("Create an archive with the options of “%1”.").arg(value);
    if (!value.isEmpty() && name == "extract-preset") return HelpLine::tr("Extract the open archive with the options of “%1”.").arg(value);
    if (!value.isEmpty() && name == "extract-folder") return HelpLine::tr("Extract to %1").arg(value);
    if (!value.isEmpty() && name == "move-to-folder") return HelpLine::tr("Move the archive file to %1").arg(value);
    const auto* text = commandTexts().value(name);
    return text ? translated(text) : QString();
}

QString buttonHelp(const QString& windowTitle, const QString& label) {
    auto name = label;
    name.remove('&');
    while (name.endsWith(QChar(0x2026)) || name.endsWith('.')) name.chop(1);
    const auto* text = buttonTexts().value(windowTitle + '/' + name);
    if (!text) text = buttonTexts().value(name);
    return text ? translated(text) : QString();
}

QLabel* addHelpLabel(QDialog* dialog) {
    if (auto* existing = helpLabel(dialog)) return existing;
    auto* label = new QLabel(dialog);
    label->setObjectName("helpLine");
    label->setWordWrap(true);
    label->setTextFormat(Qt::PlainText);
    auto font = label->font();
    font.setPointSizeF(font.pointSizeF() * 0.88);
    label->setFont(font);
    // A fixed height keeps the dialog still while the text changes.
    label->setFixedHeight(label->fontMetrics().lineSpacing() * (dialog->sizeHint().width() < 330 ? 3 : 2) + 2);
    label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    if (auto* form = qobject_cast<QFormLayout*>(dialog->layout())) form->addRow(label);
    else if (auto* box = qobject_cast<QBoxLayout*>(dialog->layout())) box->addWidget(label);
    return label;
}

HelpLine::HelpLine(QStatusBar* bar, std::function<bool()> busy, QObject* parent)
    : QObject(parent), bar_(bar), busy_(std::move(busy)) {
    // A new message is more important than help, so it takes the place of the help text.
    connect(bar, &QStatusBar::messageChanged, this, [this] {
        if (updating_) return;
        shown_.clear();
        previous_.clear();
    });
    qApp->installEventFilter(this);
}

void HelpLine::show(const QString& text, QWidget* window) {
    if (auto* label = window ? helpLabel(window) : nullptr) {
        label->setText(text);
        return;
    }
    if (!bar_ || (text.isEmpty() && shown_.isEmpty())) return;
    updating_ = true;
    if (!text.isEmpty()) {
        if (shown_.isEmpty()) previous_ = bar_->currentMessage();
        bar_->showMessage(text);
    } else if (previous_.isEmpty()) {
        bar_->clearMessage();
    } else {
        // The label of a running job stays. Other messages had their time and go away soon.
        bar_->showMessage(previous_, busy_() ? 0 : 4000);
    }
    shown_ = text;
    updating_ = false;
}

void HelpLine::watch(QMenu* menu, QWidget* window) {
    const QPointer<QWidget> target(window);
    connect(menu, &QMenu::hovered, this, [this, target](const QAction* action) {
        show(action->statusTip(), target);
        // An open macOS menu can hold back normal painting.
        if (!target && bar_) bar_->repaint();
    });
    connect(menu, &QMenu::aboutToHide, this, [this, target] { show({}, target); });
}

bool HelpLine::eventFilter(QObject* object, QEvent* event) {
    const auto type = event->type();
    if (type == QEvent::Polish || type == QEvent::Show) {
        auto* dialog = qobject_cast<QDialog*>(object);
        if (dialog && ownsHelp(dialog) && dialog->layout() && !helpLabel(dialog)) {
            const auto buttons = dialog->findChildren<QAbstractButton*>();
            if (std::any_of(buttons.begin(), buttons.end(), [](const auto* button) { return !helpFor(button).isEmpty(); })) {
                addHelpLabel(dialog);
            }
        }
    } else if (type == QEvent::Enter || type == QEvent::Leave) {
        if (const auto* button = qobject_cast<QAbstractButton*>(object)) {
            const auto text = helpFor(button);
            if (!text.isEmpty()) show(type == QEvent::Enter ? text : QString(), button->window());
        }
    }
    return QObject::eventFilter(object, event);
}

} // namespace bs
