#pragma once
// Skills page of the Qt Settings window (A10): list with enable toggles + Built-in badge, and a details editor
// (Name, When it applies, Instructions) with New / Save skill / Delete. Built-ins are read-only.
#include <QWidget>

#include <string>
#include <vector>

#include "agent/skills.h"

class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;

namespace vc::qt {

class SkillsPage : public QWidget {
    Q_OBJECT
public:
    explicit SkillsPage(QWidget* parent = nullptr);

    void apply_theme();
    void reload(const std::string& select_id = std::string());
    void select_skill(int index);
    void begin_new_skill();
    void save_skill();
    void delete_current_skill(bool confirm = true);
    void toggle_skill(int index, bool enabled);

    // Accessors for tests.
    int skill_count() const;
    int selected_index() const { return sel_; }
    bool is_builtin_selected() const;
    std::string selected_id() const;
    std::string status_text() const;
    QListWidget* list_widget() const { return list_; }
    QLineEdit* name_edit() const { return name_; }
    QLineEdit* desc_edit() const { return desc_; }
    QPlainTextEdit* instructions_edit() const { return instr_; }
    QPushButton* save_button() const { return save_btn_; }
    QPushButton* delete_button() const { return delete_btn_; }
    QPushButton* new_button() const { return new_btn_; }

private:
    void rebuild_list();
    void set_status(const QString& text, bool ok);

    QListWidget* list_ = nullptr;
    QLineEdit* name_ = nullptr;
    QLineEdit* desc_ = nullptr;
    QPlainTextEdit* instr_ = nullptr;
    QPushButton* new_btn_ = nullptr;
    QPushButton* save_btn_ = nullptr;
    QPushButton* delete_btn_ = nullptr;
    QLabel* status_ = nullptr;
    std::vector<skills::Skill> skills_;
    int sel_ = -1;
    bool new_mode_ = false;
    bool loading_ = false;
};

}  // namespace vc::qt
