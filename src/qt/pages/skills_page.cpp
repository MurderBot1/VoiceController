#include "qt/pages/skills_page.h"

#include <QFont>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStyle>
#include <QVBoxLayout>

#include "qt/pages/page_style.h"
#include "util.h"

namespace vc::qt {
namespace {

QFrame* make_card(const QString& title, QWidget* parent) {
    auto* card = new QFrame(parent);
    card->setObjectName(QStringLiteral("card"));
    auto* lay = new QVBoxLayout(card);
    lay->setContentsMargins(20, 16, 20, 18);
    lay->setSpacing(10);
    auto* t = new QLabel(title, card);
    t->setObjectName(QStringLiteral("cardTitle"));
    lay->addWidget(t);
    return card;
}

QVBoxLayout* card_layout(QFrame* card) { return static_cast<QVBoxLayout*>(card->layout()); }

QLabel* field_label(const QString& text, QWidget* parent) {
    auto* l = new QLabel(text, parent);
    l->setObjectName(QStringLiteral("fieldLabel"));
    return l;
}

}  // namespace

SkillsPage::SkillsPage(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("skillsPage"));
    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(18);

    // ---- left: skill list
    QFrame* left = make_card(QStringLiteral("Your skills"), this);
    {
        QVBoxLayout* l = card_layout(left);
        list_ = new QListWidget(left);
        list_->setObjectName(QStringLiteral("skillsList"));
        list_->setSelectionMode(QAbstractItemView::SingleSelection);
        list_->setUniformItemSizes(false);
        l->addWidget(list_, 1);
        new_btn_ = new QPushButton(QStringLiteral("+  New skill"), left);
        new_btn_->setObjectName(QStringLiteral("primary"));
        l->addWidget(new_btn_);
    }
    root->addWidget(left, 1);

    // ---- right: details
    QFrame* right = make_card(QStringLiteral("Skill details"), this);
    {
        QVBoxLayout* l = card_layout(right);
        l->addWidget(field_label(QStringLiteral("Name"), right));
        name_ = new QLineEdit(right);
        name_->setObjectName(QStringLiteral("skillNameEdit"));
        l->addWidget(name_);
        l->addWidget(field_label(QStringLiteral("When it applies (one sentence)"), right));
        desc_ = new QLineEdit(right);
        desc_->setObjectName(QStringLiteral("skillDescEdit"));
        l->addWidget(desc_);
        l->addWidget(field_label(QStringLiteral("Instructions for the assistant"), right));
        instr_ = new QPlainTextEdit(right);
        instr_->setObjectName(QStringLiteral("skillInstructionsEdit"));
        instr_->setMinimumHeight(160);
        l->addWidget(instr_, 2);
        status_ = new QLabel(right);
        status_->setObjectName(QStringLiteral("skStatus"));
        status_->setWordWrap(true);
        l->addWidget(status_);
        auto* tip = new QLabel(
            QStringLiteral("Tip: say \"create a skill that...\" and the assistant writes one for you (while Create skill "
                           "is switched on)."),
            right);
        tip->setObjectName(QStringLiteral("hint"));
        tip->setWordWrap(true);
        l->addWidget(tip);
        auto* buttons = new QHBoxLayout();
        buttons->setContentsMargins(0, 0, 0, 0);
        buttons->addStretch(1);
        delete_btn_ = new QPushButton(QStringLiteral("Delete"), right);
        delete_btn_->setObjectName(QStringLiteral("secondary"));
        buttons->addWidget(delete_btn_);
        save_btn_ = new QPushButton(QStringLiteral("Save skill"), right);
        save_btn_->setObjectName(QStringLiteral("primary"));
        buttons->addWidget(save_btn_);
        l->addLayout(buttons);
    }
    root->addWidget(right, 1);

    connect(new_btn_, &QPushButton::clicked, this, &SkillsPage::begin_new_skill);
    connect(save_btn_, &QPushButton::clicked, this, &SkillsPage::save_skill);
    connect(delete_btn_, &QPushButton::clicked, this, [this] { delete_current_skill(true); });
    connect(list_, &QListWidget::currentRowChanged, this, [this](int row) {
        if (loading_ || row < 0) return;
        select_skill(row);
    });
    connect(list_, &QListWidget::itemChanged, this, [this](QListWidgetItem* item) {
        if (loading_ || !item) return;
        const int row = list_->row(item);
        if (row < 0 || row >= static_cast<int>(skills_.size())) return;
        const bool on = item->checkState() == Qt::Checked;
        if (skills_[row].enabled == on) return;
        skills_[row].enabled = on;
        skills::set_enabled(skills_[row].id, on);
    });

    apply_theme();
    reload();
}

void SkillsPage::apply_theme() { style::apply(this); }

void SkillsPage::rebuild_list() {
    QSignalBlocker blocker(list_);
    list_->clear();
    for (const auto& sk : skills_) {
        auto* item = new QListWidgetItem();
        QString text = QString::fromStdString(sk.name);
        if (sk.builtin) text += QStringLiteral("  [Built-in]");
        text += QStringLiteral("\n") + QString::fromStdString(sk.description);
        item->setText(text);
        item->setToolTip(QString::fromStdString(sk.description));
        item->setFlags(item->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsSelectable | Qt::ItemIsEnabled);
        item->setCheckState(sk.enabled ? Qt::Checked : Qt::Unchecked);
        list_->addItem(item);
        if (sk.builtin) {
            QFont f = item->font();
            f.setBold(true);
            item->setFont(f);
        }
    }
}

void SkillsPage::reload(const std::string& select_id) {
    skills_ = skills::load();
    int sel = -1;
    if (!select_id.empty()) {
        for (size_t i = 0; i < skills_.size(); ++i)
            if (skills_[i].id == select_id) sel = static_cast<int>(i);
    } else if (!new_mode_ && sel_ >= 0 && sel_ < static_cast<int>(skills_.size())) {
        sel = sel_;
    }
    if (sel < 0 && !new_mode_ && !skills_.empty()) sel = 0;
    rebuild_list();
    if (new_mode_ && select_id.empty()) {
        loading_ = true;
        list_->setCurrentRow(-1);
        loading_ = false;
        // Keep the empty editor as-is.
        return;
    }
    loading_ = true;
    list_->setCurrentRow(sel);
    loading_ = false;
    select_skill(sel);
}

void SkillsPage::select_skill(int index) {
    const bool valid = index >= 0 && index < static_cast<int>(skills_.size());
    sel_ = valid ? index : -1;
    new_mode_ = false;
    const skills::Skill* s = valid ? &skills_[index] : nullptr;
    if (list_ && list_->currentRow() != sel_) {
        loading_ = true;
        list_->setCurrentRow(sel_);
        loading_ = false;
    }
    name_->setText(s ? QString::fromStdString(s->name) : QString());
    desc_->setText(s ? QString::fromStdString(s->description) : QString());
    instr_->setPlainText(s ? QString::fromStdString(s->instructions) : QString());
    const bool ro = !s || s->builtin;
    for (QWidget* w : {static_cast<QWidget*>(name_), static_cast<QWidget*>(desc_), static_cast<QWidget*>(instr_)}) {
        w->setEnabled(s != nullptr);
    }
    name_->setReadOnly(ro);
    desc_->setReadOnly(ro);
    instr_->setReadOnly(ro);
    save_btn_->setEnabled(s && !s->builtin);
    delete_btn_->setEnabled(s && !s->builtin);
    set_status(s && s->builtin
                   ? QStringLiteral("Built-in skill: you can switch it on or off, but not edit or delete it.")
                   : QString(),
               true);
}

void SkillsPage::begin_new_skill() {
    new_mode_ = true;
    sel_ = -1;
    loading_ = true;
    list_->setCurrentRow(-1);
    loading_ = false;
    name_->clear();
    desc_->clear();
    instr_->clear();
    for (QWidget* w : {static_cast<QWidget*>(name_), static_cast<QWidget*>(desc_), static_cast<QWidget*>(instr_)}) {
        w->setEnabled(true);
    }
    name_->setReadOnly(false);
    desc_->setReadOnly(false);
    instr_->setReadOnly(false);
    save_btn_->setEnabled(true);
    delete_btn_->setEnabled(false);
    set_status(QStringLiteral("New skill: fill in the three fields, then click Save skill."), true);
    name_->setFocus();
}

void SkillsPage::save_skill() {
    skills::Skill s;
    if (!new_mode_ && sel_ >= 0 && sel_ < static_cast<int>(skills_.size())) {
        s = skills_[sel_];  // keeps id and enabled flag
        if (s.builtin) return;
    }
    s.name = trim(name_->text().trimmed().toStdString());
    s.description = trim(desc_->text().trimmed().toStdString());
    s.instructions = trim(instr_->toPlainText().trimmed().toStdString());
    std::string err;
    if (!skills::upsert(s, &err)) {
        set_status(QString::fromStdString(err), false);
        return;
    }
    const std::string id = s.id.empty() ? skills::slugify(s.name) : s.id;
    new_mode_ = false;
    reload(id);
    set_status(QStringLiteral("Skill saved."), true);
}

void SkillsPage::delete_current_skill(bool confirm) {
    if (new_mode_ || sel_ < 0 || sel_ >= static_cast<int>(skills_.size())) return;
    if (skills_[sel_].builtin) return;
    if (confirm) {
        const auto answer = QMessageBox::question(
            this, QStringLiteral("VoiceController"),
            QStringLiteral("Delete the skill \"%1\"?").arg(QString::fromStdString(skills_[sel_].name)),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes) return;
    }
    std::string err;
    if (!skills::remove(skills_[sel_].id, &err)) {
        set_status(QString::fromStdString(err), false);
        return;
    }
    sel_ = -1;
    new_mode_ = false;
    reload();
    set_status(QStringLiteral("Skill deleted."), true);
}

void SkillsPage::toggle_skill(int index, bool enabled) {
    if (index < 0 || index >= static_cast<int>(skills_.size())) return;
    skills::set_enabled(skills_[index].id, enabled);
    skills_[index].enabled = enabled;
    if (QListWidgetItem* item = list_->item(index)) {
        loading_ = true;
        item->setCheckState(enabled ? Qt::Checked : Qt::Unchecked);
        loading_ = false;
    }
}

int SkillsPage::skill_count() const { return static_cast<int>(skills_.size()); }

bool SkillsPage::is_builtin_selected() const {
    return sel_ >= 0 && sel_ < static_cast<int>(skills_.size()) && skills_[sel_].builtin;
}

std::string SkillsPage::selected_id() const {
    if (sel_ < 0 || sel_ >= static_cast<int>(skills_.size())) return {};
    return skills_[sel_].id;
}

std::string SkillsPage::status_text() const { return status_->text().toStdString(); }

void SkillsPage::set_status(const QString& text, bool ok) {
    status_->setText(text);
    status_->setProperty("state", QString::fromLatin1(text.isEmpty() ? "" : (ok ? "ok" : "error")));
    style()->unpolish(status_);
    style()->polish(status_);
}

}  // namespace vc::qt
