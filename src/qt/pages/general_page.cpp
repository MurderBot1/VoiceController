#include "qt/pages/general_page.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMetaObject>
#include <QPoint>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QStyle>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <chrono>
#include <functional>
#include <mutex>
#include <thread>

#include "agent/providers/model_manager.h"
#include "agent/types.h"
#include "app/secrets.h"
#include "platform/hotkey.h"
#include "dictation/dictation.h"
#include "qt/binding_capture.h"
#include "qt/pages/page_style.h"
#include "util.h"

namespace vc::qt {
namespace {

struct ProviderEntry {
    const char* id;
    const char* label;
};
constexpr ProviderEntry kProviders[] = {
    {"ollama", "Ollama  -  local, free, private"},
    {"openai", "OpenAI"},
    {"anthropic", "Anthropic (Claude)"},
    {"gemini", "Google Gemini  -  free tier"},
    {"groq", "Groq  -  free tier, very fast"},
    {"openrouter", "OpenRouter"},
    {"custom", "Custom OpenAI-compatible"},
};

QFrame* make_card(const QString& title, QWidget* parent) {
    auto* card = new QFrame(parent);
    card->setObjectName(QStringLiteral("card"));
    auto* lay = new QVBoxLayout(card);
    lay->setContentsMargins(20, 16, 20, 18);
    lay->setSpacing(8);
    auto* t = new QLabel(title, card);
    t->setObjectName(QStringLiteral("cardTitle"));
    lay->addWidget(t);
    return card;
}

QVBoxLayout* card_layout(QFrame* card) { return static_cast<QVBoxLayout*>(card->layout()); }

QLabel* add_field_label(const QString& text, QWidget* parent, QVBoxLayout* lay) {
    auto* l = new QLabel(text, parent);
    l->setObjectName(QStringLiteral("fieldLabel"));
    lay->addWidget(l);
    return l;
}

QComboBox* make_combo(QWidget* parent) {
    auto* c = new QComboBox(parent);
    c->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    return c;
}

// Detached worker threads (Ollama model list, connection test, model download) post results with
// QMetaObject::invokeMethod. Posting must never race with QCoreApplication being destroyed (app quit while a request
// is in flight, or a test process exiting). A qAddPostRoutine callback runs inside ~QCoreApplication: it marks the
// gate closed under the same mutex workers use to post, so no event is posted to a dying application.
struct WorkerGate {
    std::mutex mu;
    bool closing = false;

    bool post_if_open(QCoreApplication* app, const std::function<void(QCoreApplication*)>& post) {
        if (!app) return false;
        std::lock_guard<std::mutex> lk(mu);
        if (closing) return false;
        post(app);
        return true;
    }

    void close() {
        std::lock_guard<std::mutex> lk(mu);
        closing = true;
    }
};

WorkerGate& worker_gate() {
    static WorkerGate* gate = [] {
        auto* g = new WorkerGate;  // intentionally leaked: must outlive ~QCoreApplication's post routine
        qAddPostRoutine([] { worker_gate().close(); });
        return g;
    }();
    return *gate;
}

}  // namespace

GeneralPage::GeneralPage(const Config& cfg, const HardwareInfo& hw, platform::HotkeyListener* hotkeys, QWidget* parent)
    : QWidget(parent), hw_(hw), hotkeys_(hotkeys), life_(std::make_shared<Lifetime>()) {
    setObjectName(QStringLiteral("generalPage"));

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* content = new QWidget(scroll);
    content->setObjectName(QStringLiteral("pageContent"));
    auto* columns = new QHBoxLayout(content);
    columns->setContentsMargins(0, 0, 6, 0);
    columns->setSpacing(18);
    auto* left_col = new QVBoxLayout();
    auto* right_col = new QVBoxLayout();
    left_col->setSpacing(16);
    right_col->setSpacing(16);
    columns->addLayout(left_col, 1);
    columns->addLayout(right_col, 1);
    scroll->setWidget(content);
    outer->addWidget(scroll);

    // ---- AI backend card
    QFrame* ai = make_card(QStringLiteral("AI backend"), content);
    {
        QVBoxLayout* l = card_layout(ai);
        add_field_label(QStringLiteral("Provider"), ai, l);
        provider_ = make_combo(ai);
        provider_->setObjectName(QStringLiteral("providerCombo"));
        for (const auto& p : kProviders) provider_->addItem(QString::fromLatin1(p.label), QString::fromLatin1(p.id));
        l->addWidget(provider_);

        add_field_label(QStringLiteral("Server URL"), ai, l);
        base_url_ = new QLineEdit(ai);
        base_url_->setObjectName(QStringLiteral("baseUrlEdit"));
        l->addWidget(base_url_);

        add_field_label(QStringLiteral("API key"), ai, l);
        api_key_ = new QLineEdit(ai);
        api_key_->setObjectName(QStringLiteral("apiKeyEdit"));
        api_key_->setEchoMode(QLineEdit::Password);
        l->addWidget(api_key_);

        add_field_label(QStringLiteral("Model"), ai, l);
        auto* model_row = new QHBoxLayout();
        model_row->setContentsMargins(0, 0, 0, 0);
        model_row->setSpacing(8);
        model_ = new QLineEdit(ai);
        model_->setObjectName(QStringLiteral("modelEdit"));
        model_row->addWidget(model_, 1);
        model_menu_ = new QToolButton(ai);
        model_menu_->setObjectName(QStringLiteral("modelMenu"));
        model_menu_->setText(QString::fromUtf8("\u25be"));
        model_menu_->setToolTip(QStringLiteral("Pick a model returned by Test connection"));
        model_menu_->setFixedSize(36, 36);
        model_row->addWidget(model_menu_);
        l->addLayout(model_row);

        auto* test_row = new QHBoxLayout();
        test_row->setContentsMargins(0, 0, 0, 0);
        test_row->setSpacing(12);
        test_btn_ = new QPushButton(QStringLiteral("Test connection"), ai);
        test_btn_->setObjectName(QStringLiteral("secondary"));
        test_row->addWidget(test_btn_);
        test_status_ = new QLabel(ai);
        test_status_->setObjectName(QStringLiteral("testStatus"));
        test_status_->setWordWrap(true);
        test_row->addWidget(test_status_, 1);
        l->addLayout(test_row);
    }
    left_col->addWidget(ai);

    // ---- Local models card
    QFrame* local_card = make_card(QStringLiteral("Local models (Ollama)"), content);
    {
        QVBoxLayout* l = card_layout(local_card);
        add_field_label(QStringLiteral("Model size"), local_card, l);
        auto* row = new QHBoxLayout();
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(8);
        tier_ = make_combo(local_card);
        tier_->setObjectName(QStringLiteral("tierCombo"));
        row->addWidget(tier_, 1);
        download_btn_ = new QPushButton(QStringLiteral("Download"), local_card);
        download_btn_->setObjectName(QStringLiteral("primary"));
        download_btn_->setFixedHeight(36);
        row->addWidget(download_btn_);
        cancel_btn_ = new QPushButton(QStringLiteral("Cancel"), local_card);
        cancel_btn_->setObjectName(QStringLiteral("secondary"));
        cancel_btn_->setFixedHeight(36);
        cancel_btn_->hide();
        row->addWidget(cancel_btn_);
        l->addLayout(row);
        progress_ = new QProgressBar(local_card);
        progress_->setRange(0, 1000);
        progress_->setTextVisible(false);
        progress_->hide();
        l->addWidget(progress_);
        dl_status_ = new QLabel(local_card);
        dl_status_->setObjectName(QStringLiteral("hint"));
        dl_status_->setWordWrap(true);
        dl_status_->hide();
        l->addWidget(dl_status_);
    }
    left_col->addWidget(local_card);
    left_col->addStretch(1);

    // ---- Controls card
    QFrame* controls = make_card(QStringLiteral("Controls"), content);
    {
        QVBoxLayout* l = card_layout(controls);
        add_field_label(QStringLiteral("Push-to-talk binding(s)"), controls, l);
        binding_ = new BindingCapture(hotkeys_, controls);
        binding_->setObjectName(QStringLiteral("bindingCapture"));
        l->addWidget(binding_);
        auto* hint = new QLabel(
            QStringLiteral("Click Change, then press any key or mouse button. Up to 3 bindings; hold any of them to talk."),
            controls);
        hint->setObjectName(QStringLiteral("hint"));
        hint->setWordWrap(true);
        l->addWidget(hint);

        add_field_label(QStringLiteral("Dictation binding (hold to type what you say)"), controls, l);
        dictation_ = new BindingCapture(hotkeys_, controls, true);
        dictation_->setObjectName(QStringLiteral("dictationCapture"));
        l->addWidget(dictation_);
        dictation_clash_ = new QLabel(
            QStringLiteral("Dictation clashes with push-to-talk; choose another key or button."), controls);
        dictation_clash_->setObjectName(QStringLiteral("warn"));
        dictation_clash_->setWordWrap(true);
        dictation_clash_->hide();
        l->addWidget(dictation_clash_);

        auto* pair = new QHBoxLayout();
        pair->setContentsMargins(0, 0, 0, 0);
        pair->setSpacing(12);
        auto* pos_col = new QVBoxLayout();
        pos_col->setSpacing(4);
        add_field_label(QStringLiteral("HUD position"), controls, pos_col);
        corner_ = make_combo(controls);
        corner_->setObjectName(QStringLiteral("cornerCombo"));
        corner_->addItem(QStringLiteral("Bottom right"), QStringLiteral("bottom_right"));
        corner_->addItem(QStringLiteral("Bottom left"), QStringLiteral("bottom_left"));
        pos_col->addWidget(corner_);
        pair->addLayout(pos_col, 1);
        auto* mon_col = new QVBoxLayout();
        mon_col->setSpacing(4);
        add_field_label(QStringLiteral("HUD monitor"), controls, mon_col);
        hud_monitor_ = make_combo(controls);
        hud_monitor_->setObjectName(QStringLiteral("hudMonitorCombo"));
        hud_monitor_->addItem(QStringLiteral("Main monitor"), QStringLiteral("primary"));
        hud_monitor_->addItem(QStringLiteral("Monitor of the active window"), QStringLiteral("active"));
        mon_col->addWidget(hud_monitor_);
        pair->addLayout(mon_col, 1);
        l->addLayout(pair);

        add_field_label(QStringLiteral("Speech engine"), controls, l);
        backend_ = make_combo(controls);
        backend_->setObjectName(QStringLiteral("backendCombo"));
        backend_->addItem(QStringLiteral("Auto-detect  (recommended)"), QStringLiteral("auto"));
        backend_->addItem(QStringLiteral("NVIDIA GPU  (CUDA)"), QStringLiteral("cuda"));
#ifdef __APPLE__
        backend_->addItem(QStringLiteral("Apple Silicon GPU  (CoreML)"), QStringLiteral("coreml"));
#endif
        backend_->addItem(QStringLiteral("CPU only"), QStringLiteral("cpu"));
        l->addWidget(backend_);
        const std::string gpu = hw_.best() ? hw_.best()->name : "no GPU detected";
        detected_ = new QLabel(QStringLiteral("Detected: ") + QString::fromStdString(gpu), controls);
        detected_->setObjectName(QStringLiteral("hint"));
        detected_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        detected_->setWordWrap(true);
        l->addWidget(detected_);

        add_field_label(QStringLiteral("Updates"), controls, l);
        update_ = make_combo(controls);
        update_->setObjectName(QStringLiteral("updateCombo"));
        update_->addItem(QStringLiteral("Install updates automatically"), QStringLiteral("auto"));
        update_->addItem(QStringLiteral("Notify me only"), QStringLiteral("notify"));
        update_->addItem(QStringLiteral("Never check"), QStringLiteral("off"));
        l->addWidget(update_);

        speak_ = new QCheckBox(QStringLiteral("Speak answers aloud"), controls);
        speak_->setObjectName(QStringLiteral("speakCheck"));
        l->addWidget(speak_);
        suppress_ = new QCheckBox(QStringLiteral("Block default action while push-to-talk is held"), controls);
        suppress_->setObjectName(QStringLiteral("suppressCheck"));
        l->addWidget(suppress_);
        autostart_ = new QCheckBox(QStringLiteral("Start at login"), controls);
        autostart_->setObjectName(QStringLiteral("autostartCheck"));
        l->addWidget(autostart_);
    }
    right_col->addWidget(controls);

    // ---- Privacy card
    QFrame* privacy = make_card(QStringLiteral("Privacy"), content);
    {
        auto* l = card_layout(privacy);
        auto* text = new QLabel(
            QStringLiteral("Speech recognition and spoken replies always run on your computer. With a cloud AI provider, "
                           "only the transcribed text and the results of tool calls are sent to that provider."),
            privacy);
        text->setObjectName(QStringLiteral("hint"));
        text->setWordWrap(true);
        l->addWidget(text);
        screenshots_ = new QCheckBox(QStringLiteral("Send screenshot images to cloud AI"), privacy);
        screenshots_->setObjectName(QStringLiteral("screenshotsCheck"));
        l->addWidget(screenshots_);
        // For private repositories (git_pull, ci_status). Kept in the secret store, never in config.json or logs.
        github_token_ = new QLineEdit(privacy);
        github_token_->setObjectName(QStringLiteral("githubTokenEdit"));
        github_token_->setEchoMode(QLineEdit::Password);
        l->addWidget(github_token_);
    }
    right_col->addWidget(privacy);
    right_col->addStretch(1);

    // ---- wiring
    connect(provider_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        if (!loading_) on_provider_changed(true);
    });
    connect(model_menu_, &QToolButton::clicked, this, [this] {
        QMenu menu(this);
        if (models_.empty()) {
            QAction* a = menu.addAction(QStringLiteral("Click \"Test connection\" to list available models"));
            a->setEnabled(false);
        }
        const size_t n = std::min<size_t>(models_.size(), 200);
        for (size_t i = 0; i < n; ++i) {
            QAction* a = menu.addAction(QString::fromStdString(models_[i]));
            connect(a, &QAction::triggered, this, [this, i] { model_->setText(QString::fromStdString(models_[i])); });
        }
        menu.exec(model_menu_->mapToGlobal(QPoint(0, model_menu_->height())));
    });
    connect(test_btn_, &QPushButton::clicked, this, &GeneralPage::test_connection);
    connect(download_btn_, &QPushButton::clicked, this, [this] { start_download(false); });
    connect(cancel_btn_, &QPushButton::clicked, this, [this] {
        if (dl_cancel_) dl_cancel_->store(true);
    });
    connect(tier_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        update_download_button();
        if (!loading_) emit changed();
    });
    connect(binding_, &BindingCapture::bindingsChanged, this, &GeneralPage::changed);
    connect(dictation_, &BindingCapture::bindingsChanged, this, &GeneralPage::changed);
    connect(binding_, &BindingCapture::bindingsChanged, this, &GeneralPage::update_dictation_clash);
    connect(dictation_, &BindingCapture::bindingsChanged, this, &GeneralPage::update_dictation_clash);
    connect(corner_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        if (!loading_) emit changed();
    });
    connect(hud_monitor_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        if (!loading_) emit changed();
    });
    connect(backend_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        if (!loading_) emit changed();
    });
    connect(update_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) {
        if (!loading_) emit changed();
    });
    for (QCheckBox* c : {speak_, suppress_, autostart_, screenshots_}) {
        connect(c, &QCheckBox::toggled, this, [this](bool) {
            if (!loading_) emit changed();
        });
    }
    connect(base_url_, &QLineEdit::editingFinished, this, [this] {
        if (!loading_) emit changed();
    });

    apply_theme();
    load(cfg);
}

GeneralPage::~GeneralPage() {
    life_->alive.store(false);
    if (dl_cancel_) dl_cancel_->store(true);
}

void GeneralPage::apply_theme() { style::apply(this); }

std::string GeneralPage::provider_id() const { return provider_->currentData().toString().toStdString(); }

void GeneralPage::load(const Config& cfg) {
    loading_ = true;
    int pi = provider_->findData(QString::fromStdString(cfg.provider));
    provider_->setCurrentIndex(pi >= 0 ? pi : 0);
    base_url_->setText(QString::fromStdString(cfg.base_url));
    api_key_->clear();
    model_->setText(QString::fromStdString(cfg.model));
    models_.clear();
    test_btn_->setEnabled(true);
    test_status_->setText(QString());
    test_status_->setProperty("state", QString());

    int ci = corner_->findData(QString::fromStdString(cfg.corner));
    corner_->setCurrentIndex(ci >= 0 ? ci : 0);
    int mi = hud_monitor_->findData(QString::fromStdString(cfg.hud_monitor));
    hud_monitor_->setCurrentIndex(mi >= 0 ? mi : 0);
    loaded_backend_ = cfg.backend_override;
    int bi = backend_->findData(QString::fromStdString(cfg.backend_override));
    backend_->setCurrentIndex(bi >= 0 ? bi : 0);
    int ui = update_->findData(QString::fromStdString(cfg.update_mode));
    update_->setCurrentIndex(ui >= 0 ? ui : 0);
    speak_->setChecked(cfg.tts_enabled);
    suppress_->setChecked(cfg.suppress_default_action);
    autostart_->setChecked(cfg.autostart);
    screenshots_->setChecked(cfg.send_screenshots_to_cloud);
    github_token_->clear();
    github_token_->setPlaceholderText(secrets::has_key("github")
                                          ? QStringLiteral("GitHub token saved ('remove' deletes it)")
                                          : QStringLiteral("GitHub token (private repos, optional)"));
    binding_->set_bindings(platform::Binding::parse_list(cfg.ptt_bindings));
    dictation_->set_bindings(platform::Binding::parse_list(cfg.dictation_bindings));
    update_dictation_clash();
    loading_ = false;
    on_provider_changed(false);
}

void GeneralPage::apply_to(Config& cfg) {
    cfg.provider = provider_id();
    cfg.base_url = trim(base_url_->text().trimmed().toStdString());
    if (cfg.base_url.empty()) cfg.base_url = Config::default_base_url(cfg.provider);
    cfg.model = trim(model_->text().trimmed().toStdString());
    if (cfg.model.empty()) cfg.model = Config::default_model(cfg.provider);
    std::string key = trim(api_key_->text().trimmed().toStdString());
    if (!key.empty()) secrets::set_key(cfg.provider, key);
    std::string bindings = binding_->serialized();
    if (bindings.empty()) bindings = "mouse:x1";
    cfg.ptt_bindings = bindings;
    cfg.dictation_bindings = dictation_->serialized();
    cfg.corner = corner_->currentData().toString().toStdString();
    cfg.hud_monitor = hud_monitor_->currentData().toString().toStdString();
    std::string newbe = backend_->currentData().toString().toStdString();
    if (newbe != loaded_backend_) cfg.failed_backends.clear();  // give every backend a fresh chance
    cfg.backend_override = newbe;
    cfg.update_mode = update_->currentData().toString().toStdString();
    cfg.tts_enabled = speak_->isChecked();
    cfg.suppress_default_action = suppress_->isChecked();
    cfg.autostart = autostart_->isChecked();
    cfg.send_screenshots_to_cloud = screenshots_->isChecked();
    if (const std::string gh = trim(github_token_->text().trimmed().toStdString()); !gh.empty())
        secrets::set_key("github", to_lower(gh) == "remove" ? "" : gh);
}

void GeneralPage::update_dictation_clash() {
    bool clash = false;
    for (const auto& d : dictation_->bindings())
        for (const auto& b : binding_->bindings()) clash = clash || dictation::bindings_clash(b, d);
    dictation_clash_->setVisible(clash);
}

void GeneralPage::on_provider_changed(bool user) {
    const std::string p = provider_id();
    if (user) {
        base_url_->setText(QString::fromStdString(Config::default_base_url(p)));
        model_->setText(QString::fromStdString(Config::default_model(p)));
        api_key_->clear();
        models_.clear();
        test_status_->setText(QString());
        test_status_->setProperty("state", QString());
        style()->unpolish(test_status_);
        style()->polish(test_status_);
    }
    const bool local = p == "ollama";
    const bool needs_key = !local && p != "custom";
    api_key_->setEnabled(!local);
    const QString cue = secrets::has_key(p)
                            ? QStringLiteral("Saved in the OS keychain - type to replace")
                            : (needs_key ? QStringLiteral("Paste your API key") : QStringLiteral("Optional"));
    api_key_->setPlaceholderText(cue);
    base_url_->setEnabled(local || p == "custom");
    if (local) {
        tier_->setEnabled(true);
        download_btn_->setEnabled(true);
        refresh_local_models();
    } else {
        if (dl_cancel_ && downloading_) dl_cancel_->store(true);
        tier_->blockSignals(true);
        tier_->clear();
        tier_->addItem(QStringLiteral("Select Ollama as the provider to manage local models"));
        tier_->blockSignals(false);
        tier_->setEnabled(false);
        download_btn_->setEnabled(false);
        if (!downloading_) {
            dl_status_->clear();
            dl_status_->hide();
            progress_->hide();
        }
    }
    if (user) emit changed();
}

bool GeneralPage::tier_installed(int idx) const {
    const auto& tiers = ollama_mgr::tiers();
    if (idx < 0 || idx >= static_cast<int>(tiers.size())) return false;
    const std::string tag = tiers[idx].tag;
    return std::find(installed_.begin(), installed_.end(), tag) != installed_.end() ||
           std::find(installed_.begin(), installed_.end(), tag + ":latest") != installed_.end();
}

void GeneralPage::update_tier_items() {
    if (provider_id() != "ollama") return;
    const int sel = std::max(0, tier_->currentIndex());
    tier_->blockSignals(true);
    tier_->clear();
    int i = 0;
    for (const auto& t : ollama_mgr::tiers()) {
        const QString label = QStringLiteral("%1   %2   %3 GB   -   %4%5")
                                  .arg(QString::fromLatin1(t.size))
                                  .arg(QString::fromLatin1(t.tag))
                                  .arg(t.download_gb, 0, 'f', 1)
                                  .arg(QString::fromStdString(ollama_mgr::fit_badge(t, hw_)))
                                  .arg(tier_installed(i) ? QStringLiteral("   (installed)") : QString());
        tier_->addItem(label, QString::fromLatin1(t.tag));
        ++i;
    }
    if (tier_->count() > 0) tier_->setCurrentIndex(std::min(sel, tier_->count() - 1));
    tier_->blockSignals(false);
    update_download_button();
}

void GeneralPage::update_download_button() {
    download_btn_->setText(tier_installed(tier_->currentIndex()) ? QStringLiteral("Use model")
                                                                 : QStringLiteral("Download"));
}

void GeneralPage::refresh_local_models() {
    update_tier_items();
    if (!downloading_) set_dl_status(QStringLiteral("Checking Ollama..."));
    const std::string url = base_url_->text().trimmed().toStdString();
    auto life = life_;
    GeneralPage* self = this;
    WorkerGate* gate = &worker_gate();
    QCoreApplication* app = QCoreApplication::instance();
    std::thread([life, self, url, gate, app] {
        std::vector<ollama_mgr::LocalModel> models;
        const bool ok = ollama_mgr::list_installed(url, &models, nullptr);
        std::vector<std::string> names;
        names.reserve(models.size());
        for (const auto& m : models) names.push_back(m.name);
        gate->post_if_open(app, [life, self, ok, names](QCoreApplication* ctx) {
            QMetaObject::invokeMethod(
                ctx,
                [life, self, ok, names] {
                    if (!life->alive.load()) return;
                    self->on_local_models(ok, names);
                },
                Qt::QueuedConnection);
        });
    }).detach();
}

void GeneralPage::on_local_models(bool ok, const std::vector<std::string>& names) {
    installed_ = names;
    update_tier_items();
    if (downloading_) return;
    set_dl_status(ok ? QStringLiteral("%1 model(s) installed in Ollama.").arg(static_cast<int>(names.size()))
                     : QStringLiteral("Ollama isn't running yet - Download will install and start it for you."));
}

void GeneralPage::test_connection() {
    const std::string p = provider_id();
    const std::string url = base_url_->text().trimmed().toStdString();
    const std::string model = model_->text().trimmed().toStdString();
    std::string key = trim(api_key_->text().trimmed().toStdString());
    if (key.empty()) key = secrets::get_key(p);
    test_status_->setText(QStringLiteral("Testing..."));
    test_status_->setProperty("state", QString());
    style()->unpolish(test_status_);
    style()->polish(test_status_);
    test_btn_->setEnabled(false);
    auto life = life_;
    GeneralPage* self = this;
    WorkerGate* gate = &worker_gate();
    QCoreApplication* app = QCoreApplication::instance();
    std::thread([life, self, p, url, model, key, gate, app] {
        agent::TestResult r;
        try {
            auto prov = agent::make_provider(p, url, model, key);
            if (prov)
                r = prov->test();
            else
                r.message = "Unknown AI provider.";
        } catch (...) {
            r.ok = false;
            r.message = "The connection test failed.";
        }
        gate->post_if_open(app, [life, self, r](QCoreApplication* ctx) {
            QMetaObject::invokeMethod(
                ctx,
                [life, self, r] {
                    if (!life->alive.load()) return;
                    self->on_test_result(r.ok, r.message, r.models);
                },
                Qt::QueuedConnection);
        });
    }).detach();
}

void GeneralPage::on_test_result(bool ok, const std::string& message, const std::vector<std::string>& models) {
    test_btn_->setEnabled(true);
    test_status_->setText(QString::fromStdString(message));
    test_status_->setProperty("state", QString::fromLatin1(ok ? "ok" : "error"));
    style()->unpolish(test_status_);
    style()->polish(test_status_);
    if (ok) models_ = models;
}

void GeneralPage::set_dl_status(const QString& s) {
    dl_status_->setText(s);
    dl_status_->setVisible(!s.isEmpty());
}

void GeneralPage::set_dl_progress(const QString& s, int permille) {
    dl_status_->setText(s);
    dl_status_->setVisible(true);
    progress_->setValue(std::clamp(permille, 0, 1000));
    progress_->show();
}

QString GeneralPage::status_text() const { return dl_status_->text(); }

void GeneralPage::start_download(bool confirmed) {
    if (downloading_) return;
    const auto& tiers = ollama_mgr::tiers();
    const int idx = tier_->currentIndex();
    if (idx < 0 || idx >= static_cast<int>(tiers.size())) return;
    const auto& tier = tiers[idx];
    const std::string tag = tier.tag;
    if (tier_installed(idx)) {
        model_->setText(QString::fromStdString(tag));
        set_dl_status(QString::fromStdString(tag + " selected."));
        emit changed();
        return;
    }
    if (!confirmed && ollama_mgr::fit_badge(tier, hw_) == "Requires more memory") {
        const auto answer = QMessageBox::question(
            this, QStringLiteral("VoiceController"),
            QStringLiteral("This model needs about %1 GB of memory and your computer has less. It will probably be "
                           "very slow or fail to load.\n\nDownload anyway?")
                .arg(static_cast<int>(tier.need_gb)),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes) return;
    }
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    dl_cancel_ = cancel;
    downloading_ = true;
    download_btn_->hide();
    cancel_btn_->show();
    tier_->setEnabled(false);
    progress_->setValue(0);
    progress_->show();
    set_dl_status(QStringLiteral("Preparing..."));

    const std::string url = base_url_->text().trimmed().toStdString();
    auto life = life_;
    GeneralPage* self = this;
    WorkerGate* gate = &worker_gate();
    QCoreApplication* app = QCoreApplication::instance();
    std::thread([life, self, url, tag, cancel, gate, app] {
        auto post = [life, self, gate, app](std::function<void(GeneralPage&)> fn) {
            gate->post_if_open(app, [life, self, fn = std::move(fn)](QCoreApplication* ctx) {
                QMetaObject::invokeMethod(
                    ctx,
                    [life, self, fn] {
                        if (!life->alive.load()) return;
                        fn(*self);
                    },
                    Qt::QueuedConnection);
            });
        };
        std::string err;
        auto say = [cancel, &post](const std::string& s) {
            if (cancel->load()) return;
            post([s](GeneralPage& page) { page.set_dl_status(QString::fromStdString(s)); });
        };
        bool ok = ollama_mgr::ensure_ready(url, say, cancel.get(), &err);
        if (ok) {
            auto last = std::chrono::steady_clock::now();
            ok = ollama_mgr::pull(
                url, tag,
                [cancel, &post, &last](const std::string& st, unsigned long long done, unsigned long long total) {
                    if (cancel->load()) return;
                    const auto now = std::chrono::steady_clock::now();
                    if (now - last < std::chrono::milliseconds(120) && done != total) return;
                    last = now;
                    const int permille = total ? static_cast<int>(done * 1000 / total) : 0;
                    QString msg;
                    if (total)
                        msg = QStringLiteral("%1:  %2 / %3 GB")
                                  .arg(QString::fromStdString(st.substr(0, 40)))
                                  .arg(static_cast<double>(done) / 1e9, 0, 'f', 2)
                                  .arg(static_cast<double>(total) / 1e9, 0, 'f', 2);
                    else
                        msg = QString::fromStdString(st);
                    post([msg, permille](GeneralPage& page) { page.set_dl_progress(msg, permille); });
                },
                cancel.get(), &err);
        }
        const bool cancelled = cancel->load();
        post([ok, err, tag, cancelled](GeneralPage& page) { page.on_download_finished(ok, err, tag, cancelled); });
    }).detach();
}

void GeneralPage::on_download_finished(bool ok, const std::string& err, const std::string& tag, bool cancelled) {
    downloading_ = false;
    cancel_btn_->hide();
    download_btn_->show();
    tier_->setEnabled(provider_id() == "ollama");
    progress_->hide();
    if (ok) {
        set_dl_status(QString::fromStdString(tag + " downloaded and selected."));
        model_->setText(QString::fromStdString(tag));
        emit changed();
        refresh_local_models();
    } else {
        set_dl_status(cancelled ? QStringLiteral("Download cancelled.")
                                : QString::fromStdString("Failed: " + err));
    }
}

}  // namespace vc::qt
