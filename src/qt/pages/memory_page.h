#pragma once
// Memory page of the Qt Settings window: what the assistant remembers (one fact per line, editable) and the saved
// routines (read-only). No signals or slots of its own, so it needs no moc.
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QVBoxLayout>
#include <QWidget>

#include <string>
#include <vector>

#include "agent/memory.h"
#include "agent/routines.h"
#include "tools/registry.h"

namespace vc::qt {

class MemoryPage : public QWidget {
public:
    explicit MemoryPage(QWidget* parent = nullptr) : QWidget(parent) {
        auto* v = new QVBoxLayout(this);
        v->setContentsMargins(0, 0, 0, 0);
        v->addWidget(new QLabel(QStringLiteral("Remembered facts (one per line)"), this));
        facts_ = new QPlainTextEdit(this);
        v->addWidget(facts_, 1);
        auto* row = new QHBoxLayout();
        status_ = new QLabel(this);
        status_->setWordWrap(true);
        row->addWidget(status_, 1);
        auto* save = new QPushButton(QStringLiteral("Save memory"), this);
        save->setObjectName(QStringLiteral("primary"));
        row->addWidget(save);
        v->addLayout(row);
        v->addWidget(new QLabel(QStringLiteral("Routines (say \"delete the ... routine\" to remove one)"), this));
        routines_ = new QPlainTextEdit(this);
        routines_->setReadOnly(true);
        v->addWidget(routines_, 1);
        connect(save, &QPushButton::clicked, this, [this] { save_facts(); });
    }

    void reload() {
        QString facts;
        for (auto& f : memory::load()) facts += QString::fromStdString(f.text) + QLatin1Char('\n');
        facts_->setPlainText(facts);
        tools::Registry reg;
        tools::register_builtin_tools(reg);
        std::string text;
        for (auto& r : routines::load()) text += routines::describe(r, reg) + "\n\n";
        routines_->setPlainText(QString::fromStdString(text.empty() ? "No routines yet." : text));
        status_->clear();
    }

private:
    void save_facts() {
        std::vector<std::string> lines;
        for (const QString& l : facts_->toPlainText().split(QLatin1Char('\n'))) lines.push_back(l.toStdString());
        std::string err;
        const bool ok = memory::replace_all(lines, &err);
        if (ok) reload();
        status_->setText(ok ? QStringLiteral("Saved.") : QString::fromStdString(err));
    }

    QPlainTextEdit* facts_ = nullptr;
    QPlainTextEdit* routines_ = nullptr;
    QLabel* status_ = nullptr;
};

}  // namespace vc::qt
