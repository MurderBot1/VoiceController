#pragma once
// Tools page of the Qt Settings window (the "Tools" view of the Windows window): every built-in, plugin and MCP tool with
// its safety tier and parameters; plugin tools can be deleted and everything reloaded. No signals or slots of its own,
// so it needs no moc.
#include <QDesktopServices>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "tools/builtin.h"
#include "tools/mcp.h"
#include "tools/plugins.h"
#include "tools/registry.h"
#include "util.h"

namespace vc::qt {

class ToolsPage : public QWidget {
public:
    // `reload_live` re-reads plugin manifests and mcp.json into the running assistant.
    explicit ToolsPage(std::function<void()> reload_live, QWidget* parent = nullptr)
        : QWidget(parent), reload_live_(std::move(reload_live)) {
        auto* v = new QVBoxLayout(this);
        v->setContentsMargins(0, 0, 0, 0);
        auto* columns = new QHBoxLayout();
        list_ = new QListWidget(this);
        list_->setObjectName(QStringLiteral("toolsList"));
        columns->addWidget(list_, 1);
        details_ = new QPlainTextEdit(this);
        details_->setReadOnly(true);
        columns->addWidget(details_, 1);
        v->addLayout(columns, 1);
        status_ = new QLabel(this);
        status_->setWordWrap(true);
        v->addWidget(status_);
        auto* row = new QHBoxLayout();
        auto button = [this, row](const char* text, const char* name) {
            auto* b = new QPushButton(QString::fromLatin1(text), this);
            b->setObjectName(QString::fromLatin1(name));
            row->addWidget(b);
            return b;
        };
        auto* open = button("Open tools folder", "secondary");
        row->addStretch(1);
        delete_ = button("Delete tool", "secondary");
        auto* again = button("Reload tools", "primary");
        v->addLayout(row);
        connect(open, &QPushButton::clicked, this, [] {
            std::error_code ec;
            std::filesystem::create_directories(plugins::tools_dir(), ec);
            QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdString(plugins::tools_dir().string())));
        });
        connect(again, &QPushButton::clicked, this, [this] {
            if (reload_live_) reload_live_();
            reload();
        });
        connect(delete_, &QPushButton::clicked, this, [this] { delete_selected(); });
        connect(list_, &QListWidget::currentRowChanged, this, [this](int i) { select(i); });
    }

    void reload() {
        const QString keep = list_->currentItem() ? list_->currentItem()->data(Qt::UserRole).toString() : QString();
        // A private registry gives the current list (built-ins + plugin manifests) without touching the live one.
        tools::Registry reg;
        tools::register_builtin_tools(reg);
        plugins::load_into(reg);
        tools_ = reg.list();
        const auto snap = mcp::snapshot();  // the running app's MCP servers
        for (const auto& t : snap.tools) tools_.push_back(t);
        auto rank = [](const tools::ToolInfo& t) { return t.source == "builtin" ? 0 : t.source == "plugin" ? 1 : 2; };
        std::stable_sort(tools_.begin(), tools_.end(),
                         [&](const tools::ToolInfo& a, const tools::ToolInfo& b) { return rank(a) < rank(b); });
        list_->clear();
        int pick = 0, counts[3] = {0, 0, 0};
        for (size_t i = 0; i < tools_.size(); ++i) {
            const auto& t = tools_[i];
            ++counts[rank(t)];
            const QString name = QString::fromStdString(t.name);
            auto* item = new QListWidgetItem(QStringLiteral("%1   [%2, %3]").arg(name, tier_name(t.tier),
                                                                              QString::fromStdString(t.source)));
            item->setData(Qt::UserRole, name);
            list_->addItem(item);
            if (name == keep) pick = static_cast<int>(i);
        }
        QString summary = QStringLiteral("%1 built-in, %2 plugin and %3 MCP tool(s).").arg(counts[0]).arg(counts[1]).arg(counts[2]);
        for (const auto& e : snap.config_errors) summary += QStringLiteral(" mcp.json: %1.").arg(QString::fromStdString(e));
        for (const auto& m : snap.servers) {
            const QString server = QString::fromStdString(m.name);
            if (m.state == "connecting") summary += QStringLiteral(" MCP server %1 is still connecting (press Reload tools).").arg(server);
            else if (m.state == "error")
                summary += QStringLiteral(" MCP server %1 failed: %2.").arg(server, QString::fromStdString(m.message));
        }
        status_->setText(summary);
        if (!tools_.empty()) list_->setCurrentRow(pick);
        select(list_->currentRow());
    }

private:
    static QString tier_name(tools::Tier t) {
        return t == tools::Tier::Confirm ? QStringLiteral("confirm")
               : t == tools::Tier::Moderate ? QStringLiteral("moderate")
                                            : QStringLiteral("safe");
    }

    void select(int i) {
        const bool valid = i >= 0 && i < static_cast<int>(tools_.size());
        delete_->setEnabled(valid && tools_[i].source == "plugin");
        details_->setPlainText(valid ? QString::fromStdString(describe(tools_[i])) : QString());
    }

    static std::string describe(const tools::ToolInfo& t) {
        std::string s = t.description + "\n\nParameters\n";
        const auto props = t.parameters.value("properties", nlohmann::json::object());
        const auto required = t.parameters.value("required", nlohmann::json::array());
        if (!props.is_object() || props.empty()) s += "  (none)\n";
        else
            for (auto it = props.begin(); it != props.end(); ++it) {
                const bool req = std::find(required.begin(), required.end(), nlohmann::json(it.key())) != required.end();
                s += "  " + it.key() + " (" + it.value().value("type", "any") + (req ? ", required" : "") + ")";
                if (const std::string d = it.value().value("description", ""); !d.empty()) s += " - " + d;
                s += "\n";
            }
        s += "\nSafety tier: ";
        s += t.tier == tools::Tier::Confirm    ? "confirm (asks you to Allow before every call)"
             : t.tier == tools::Tier::Moderate ? "moderate (runs immediately and shows on the HUD)"
                                               : "safe (runs immediately)";
        s += "\n";
        if (!t.available) s += "Currently hidden from the assistant (its skill is switched off).\n";
        if (t.source == "builtin") return s + "\nSource: built-in (part of the app).\n";
        if (t.source == "mcp") return s + "\nSource: MCP server, configured in " + mcp::config_path().string() + "\n";
        s += "\nSource: plugin, file " + (plugins::tools_dir() / (t.name + ".json")).string() + "\n";
        for (const auto& m : plugins::list_manifests()) {
            if (m.value("name", "") != t.name || !m.contains("run")) continue;
            std::string run = m["run"].dump(2);
            if (run.size() > 1200) run = run.substr(0, 1200) + "...";
            s += "\nHow it runs\n" + run + "\n";
            break;
        }
        return s;
    }

    void delete_selected() {
        const int i = list_->currentRow();
        if (i < 0 || i >= static_cast<int>(tools_.size()) || tools_[i].source != "plugin") return;
        const auto answer = QMessageBox::question(
            this, QStringLiteral("VoiceController"),
            QStringLiteral("Delete the plugin tool \"%1\"?\nIts JSON file will be removed.")
                .arg(QString::fromStdString(tools_[i].name)),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes) return;
        std::string err;
        if (!plugins::remove_tool(tools_[i].name, &err)) {
            status_->setText(QString::fromStdString(err));
            return;
        }
        if (reload_live_) reload_live_();
        reload();
    }

    std::function<void()> reload_live_;
    QListWidget* list_ = nullptr;
    QPlainTextEdit* details_ = nullptr;
    QLabel* status_ = nullptr;
    QPushButton* delete_ = nullptr;
    std::vector<tools::ToolInfo> tools_;
};

}  // namespace vc::qt
