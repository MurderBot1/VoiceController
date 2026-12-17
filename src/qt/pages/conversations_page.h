#pragma once
// Conversations page of the Qt Settings window (A10): history list (newest first, status dot, time, step count) and
// full details (transcript, tool steps with results, answer/error, provider/model, duration), plus Clear history.
#include <QWidget>

#include <string>
#include <vector>

#include "agent/history.h"

class QLabel;
class QListWidget;
class QPlainTextEdit;
class QPushButton;

namespace vc::qt {

class ConversationsPage : public QWidget {
    Q_OBJECT
public:
    explicit ConversationsPage(QWidget* parent = nullptr);

    void apply_theme();
    void reload();
    void select_conversation(int index);
    void clear_history(bool confirm = true);

    // Accessors for tests.
    int count() const { return static_cast<int>(convs_.size()); }
    int selected_index() const { return sel_; }
    std::string selected_transcript() const;
    QString detail_text() const;
    QString meta_text() const;
    bool meta_failed() const;
    QListWidget* list_widget() const { return list_; }
    QPushButton* clear_button() const { return clear_btn_; }

private:
    void rebuild_rows();

    QListWidget* list_ = nullptr;
    QPlainTextEdit* detail_ = nullptr;
    QLabel* meta_ = nullptr;
    QPushButton* clear_btn_ = nullptr;
    std::vector<history::Entry> convs_;
    int sel_ = -1;
    bool loading_ = false;
};

}  // namespace vc::qt
