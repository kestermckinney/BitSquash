#pragma once

#include <QString>

#include <array>

class QDialogButtonBox;
class QWidget;

namespace bs {

// The topics that the app opens itself. Each one is the id of an <article> in help/index.html.
enum class HelpTopic { Start, CreateArchive, ExtractFiles, Passwords, ChangeArchive, Queue };
inline constexpr std::array helpTopics{HelpTopic::Start, HelpTopic::CreateArchive, HelpTopic::ExtractFiles,
                                       HelpTopic::Passwords, HelpTopic::ChangeArchive, HelpTopic::Queue};
QString helpTopicId(HelpTopic topic);

void showHelp(QWidget* parent, HelpTopic topic = HelpTopic::Start);
// Adds a Help button that opens the topic of the dialog.
void addHelpButton(QDialogButtonBox* buttons, HelpTopic topic);

} // namespace bs
