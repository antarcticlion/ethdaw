#include "ui/vst3_editor_window.hpp"
#include "core/app_info.hpp"

#include <QFileDialog>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QSocketNotifier>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>
#include <atomic>
#include <memory>
#include <vector>

namespace ethdaw {

namespace {

inline vst3::FIDString hostPlatformViewType() {
#if defined(_WIN32)
    return vst3::kPlatformTypeHWND;
#else
    return vst3::kPlatformTypeX11EmbedWindowID;
#endif
}

inline const char* hostPlatformBadgeText() {
#if defined(_WIN32)
    return "VST3 HWND";
#else
    return "VST3 X11";
#endif
}

} // namespace

// Host-side IPlugFrame + Linux::IRunLoop backed by Qt QTimer and QSocketNotifier
class Vst3HostPlugFrame final : public vst3::IPlugFrame,
                                public vst3::IRunLoop {
public:
    explicit Vst3HostPlugFrame(Vst3EditorWindow* owner) : owner_(owner) {}

    ~Vst3HostPlugFrame() {
        clearAllRunLoopHandlers();
    }

    void detachOwner() {
        owner_ = nullptr;
        clearAllRunLoopHandlers();
    }

    // ---- FUnknown ----
    vst3::tresult ETH_VST3_API queryInterface(const vst3::TUID _iid, void** obj) override {
        if (!obj) return vst3::kInvalidArgument;
        if (vst3::uidEqual(_iid, vst3::kFUnknownIID.data) ||
            vst3::uidEqual(_iid, vst3::kIPlugFrameIID.data)) {
            addRef();
            *obj = static_cast<vst3::IPlugFrame*>(this);
            return vst3::kResultOk;
        }
#if !defined(_WIN32)
        if (vst3::uidEqual(_iid, vst3::kIRunLoopIID.data)) {
            addRef();
            *obj = static_cast<vst3::IRunLoop*>(this);
            return vst3::kResultOk;
        }
#endif
        *obj = nullptr;
        return vst3::kNoInterface;
    }

    vst3::uint32 ETH_VST3_API addRef() override { return ++ref_count_; }
    vst3::uint32 ETH_VST3_API release() override {
        vst3::uint32 r = --ref_count_;
        if (r == 0) delete this;
        return r;
    }

    // ---- IPlugFrame ----
    vst3::tresult ETH_VST3_API resizeView(vst3::IPlugView* view, vst3::ViewRect* newSize) override {
        if (!owner_ || !view || !newSize) return vst3::kInvalidArgument;
        int w = std::max(1, static_cast<int>(newSize->right - newSize->left));
        int h = std::max(1, static_cast<int>(newSize->bottom - newSize->top));
        // Plugins may call from their own UI thread (e.g. SurfGM X11 loop);
        // QWidget resizing must happen on the GUI thread.
        QPointer<Vst3EditorWindow> guard = owner_;
        QMetaObject::invokeMethod(owner_, [guard, w, h]() {
            if (guard) guard->handlePluginResizeRequest(w, h);
        }, Qt::QueuedConnection);
        return vst3::kResultOk;
    }

    // ---- Linux::IRunLoop ----
    vst3::tresult ETH_VST3_API registerEventHandler(vst3::IEventHandler* handler,
                                                    vst3::FileDescriptor fd) override {
        if (!handler || fd < 0) return vst3::kInvalidArgument;
        // Replace existing entry for same handler+fd if any
        unregisterEventHandler(handler);

        auto entry = std::make_unique<FdEntry>();
        entry->handler = handler;
        entry->fd = fd;
        handler->addRef();

        entry->notifier = std::make_unique<QSocketNotifier>(fd, QSocketNotifier::Read);
        QObject::connect(entry->notifier.get(), &QSocketNotifier::activated,
                         [this, handler, fd](int) {
                             fd_callbacks_.fetch_add(1, std::memory_order_relaxed);
                             handler->onFDIsSet(fd);
                         });
        fd_entries_.push_back(std::move(entry));
        return vst3::kResultOk;
    }

    vst3::tresult ETH_VST3_API unregisterEventHandler(vst3::IEventHandler* handler) override {
        if (!handler) return vst3::kInvalidArgument;
        bool removed_any = false;
        for (auto it = fd_entries_.begin(); it != fd_entries_.end(); ) {
            if ((*it)->handler == handler) {
                (*it)->notifier->setEnabled(false);
                (*it)->notifier.reset();
                (*it)->handler->release();
                it = fd_entries_.erase(it);
                removed_any = true;
            } else {
                ++it;
            }
        }
        return removed_any ? vst3::kResultOk : vst3::kResultFalse;
    }

    vst3::tresult ETH_VST3_API registerTimer(vst3::ITimerHandler* handler,
                                             vst3::TimerInterval milliseconds) override {
        if (!handler) return vst3::kInvalidArgument;
        unregisterTimer(handler);

        auto entry = std::make_unique<TimerEntry>();
        entry->handler = handler;
        handler->addRef();

        entry->timer = std::make_unique<QTimer>();
        entry->timer->setInterval(std::max<int>(1, static_cast<int>(milliseconds)));
        QObject::connect(entry->timer.get(), &QTimer::timeout, [this, handler]() {
            timer_callbacks_.fetch_add(1, std::memory_order_relaxed);
            handler->onTimer();
        });
        entry->timer->start();
        timer_entries_.push_back(std::move(entry));
        return vst3::kResultOk;
    }

    vst3::tresult ETH_VST3_API unregisterTimer(vst3::ITimerHandler* handler) override {
        if (!handler) return vst3::kInvalidArgument;
        bool removed_any = false;
        for (auto it = timer_entries_.begin(); it != timer_entries_.end(); ) {
            if ((*it)->handler == handler) {
                (*it)->timer->stop();
                (*it)->timer.reset();
                (*it)->handler->release();
                it = timer_entries_.erase(it);
                removed_any = true;
            } else {
                ++it;
            }
        }
        return removed_any ? vst3::kResultOk : vst3::kResultFalse;
    }

    void clearAllRunLoopHandlers() {
        for (auto& e : timer_entries_) {
            if (e->timer) e->timer->stop();
            e->timer.reset();
            if (e->handler) e->handler->release();
        }
        timer_entries_.clear();

        for (auto& e : fd_entries_) {
            if (e->notifier) e->notifier->setEnabled(false);
            e->notifier.reset();
            if (e->handler) e->handler->release();
        }
        fd_entries_.clear();
    }

    int activeTimerCount() const { return static_cast<int>(timer_entries_.size()); }
    int activeFdCount() const { return static_cast<int>(fd_entries_.size()); }
    uint64_t timerCallbacks() const { return timer_callbacks_.load(std::memory_order_relaxed); }
    uint64_t fdCallbacks() const { return fd_callbacks_.load(std::memory_order_relaxed); }

private:
    struct FdEntry {
        vst3::IEventHandler* handler = nullptr;
        vst3::FileDescriptor fd = -1;
        std::unique_ptr<QSocketNotifier> notifier;
    };
    struct TimerEntry {
        vst3::ITimerHandler* handler = nullptr;
        std::unique_ptr<QTimer> timer;
    };

    std::atomic<vst3::uint32> ref_count_{1};
    Vst3EditorWindow* owner_ = nullptr;
    std::vector<std::unique_ptr<FdEntry>> fd_entries_;
    std::vector<std::unique_ptr<TimerEntry>> timer_entries_;
    std::atomic<uint64_t> timer_callbacks_{0};
    std::atomic<uint64_t> fd_callbacks_{0};
};

Vst3EditorWindow::Vst3EditorWindow(MixerEngine* engine,
                                   const InstrumentSlot& slot,
                                   const std::string& resolved_state_path,
                                   QWidget* parent)
    : QMainWindow(parent),
      engine_(engine),
      slot_(slot),
      resolved_state_path_(resolved_state_path) {
    setWindowTitle(QString::fromUtf8(kAppDisplayName) + " — VST3 GUI: " + QString::fromStdString(slot_.name));

    auto* root = new QWidget(this);
    auto* lay = new QVBoxLayout(root);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);

    // Compact host header bar above embedded plugin canvas
    auto* bar = new QWidget(root);
    bar->setFixedHeight(top_bar_height_);
    bar->setStyleSheet(
        "QWidget { background: #1E2228; color: #E2E6EE; border-bottom: 1px solid #3A404D; }"
        "QPushButton { background: #343A44; color: #E8ECF2; border: 1px solid #4A5260; border-radius: 3px; padding: 2px 8px; font-size: 10px; }"
        "QPushButton:hover { background: #434B58; }"
    );
    auto* blay = new QHBoxLayout(bar);
    blay->setContentsMargins(8, 3, 8, 3);
    blay->setSpacing(6);

    auto* badge = new QLabel(hostPlatformBadgeText(), bar);
    badge->setStyleSheet("background: #2C5E9E; color: white; font-weight: bold; font-size: 9px; padding: 2px 6px; border-radius: 2px; border: none;");
    blay->addWidget(badge);

    auto* name_lbl = new QLabel(QString::fromStdString(slot_.name), bar);
    name_lbl->setStyleSheet("font-weight: bold; font-size: 11px; border: none;");
    blay->addWidget(name_lbl);

    size_label_ = new QLabel("", bar);
    size_label_->setStyleSheet("color: #9AA4B2; font-family: monospace; font-size: 10px; border: none;");
    blay->addWidget(size_label_);
    blay->addStretch(1);

    auto* params_btn = new QPushButton("Parameters...", bar);
    auto* load_btn   = new QPushButton("Load .vststate", bar);
    auto* save_btn   = new QPushButton("Save .vststate", bar);
    blay->addWidget(params_btn);
    blay->addWidget(load_btn);
    blay->addWidget(save_btn);
    lay->addWidget(bar);

    // Native child surface for VST3 IPlugView embedding
    container_ = new QWidget(root);
    container_->setAttribute(Qt::WA_NativeWindow, true);
    container_->setAttribute(Qt::WA_DontCreateNativeAncestors, true);
    container_->setStyleSheet("background: #14171C;");
    container_->setMinimumSize(160, 100);
    lay->addWidget(container_, 1);

    setCentralWidget(root);

    connect(params_btn, &QPushButton::clicked, this, [this]() {
        emit openGenericParamsRequested(QString::fromStdString(slot_.id));
    });
    connect(save_btn, &QPushButton::clicked, this, &Vst3EditorWindow::onSaveState);
    connect(load_btn, &QPushButton::clicked, this, &Vst3EditorWindow::onLoadState);
}

Vst3EditorWindow::~Vst3EditorWindow() {
    detachView();
}

bool Vst3EditorWindow::attachView(vst3::IPlugView* view) {
    detachView();
    if (!view) return false;

    vst3::FIDString ptype = hostPlatformViewType();
    if (view->isPlatformTypeSupported(ptype) != vst3::kResultTrue) {
        return false;
    }

    view_ = view;
    view_->addRef();

    plug_frame_ = new Vst3HostPlugFrame(this);
    // VST3 contract: setFrame() MUST be called before attached() so plugin can query IRunLoop
    view_->setFrame(static_cast<vst3::IPlugFrame*>(plug_frame_));

    vst3::ViewRect vr{0, 0, 480, 320};
    if (view_->getSize(&vr) == vst3::kResultOk) {
        int w = std::max(160, static_cast<int>(vr.right - vr.left));
        int h = std::max(100, static_cast<int>(vr.bottom - vr.top));
        resizing_guard_ = true;
        container_->resize(w, h);
        if (view_->canResize() == vst3::kResultTrue) {
            setMinimumSize(200, 120 + top_bar_height_);
            setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
            resize(w, h + top_bar_height_);
        } else {
            setFixedSize(w, h + top_bar_height_);
        }
        updateSizeLabel(w, h);
        resizing_guard_ = false;
    }

    // Force native platform handle allocation (X11 Window ID or Win32 HWND)
    WId native_id = container_->winId();
    void* parent_ptr = reinterpret_cast<void*>(static_cast<uintptr_t>(native_id));

    if (view_->attached(parent_ptr, ptype) != vst3::kResultOk) {
        detachView();
        return false;
    }

    attached_ = true;
    return true;
}

void Vst3EditorWindow::detachView() {
    if (view_) {
        if (attached_) {
            view_->removed();
            attached_ = false;
        }
        view_->setFrame(nullptr);
        view_->release();
        view_ = nullptr;
    }
    if (plug_frame_) {
        plug_frame_->detachOwner();
        plug_frame_->release();
        plug_frame_ = nullptr;
    }
}

QSize Vst3EditorWindow::embeddedViewSize() const {
    return container_ ? container_->size() : QSize(0, 0);
}

void Vst3EditorWindow::updateSizeLabel(int w, int h) {
    if (size_label_) {
        size_label_->setText(QString("(%1 x %2)").arg(w).arg(h));
    }
}

void Vst3EditorWindow::handlePluginResizeRequest(int width, int height) {
    if (!view_ || resizing_guard_) return;
    resizing_guard_ = true;

    int w = std::max(160, width);
    int h = std::max(100, height);
    container_->resize(w, h);
    if (view_->canResize() == vst3::kResultTrue) {
        resize(w, h + top_bar_height_);
    } else {
        setFixedSize(w, h + top_bar_height_);
    }
    vst3::ViewRect vr{0, 0, w, h};
    view_->onSize(&vr);
    updateSizeLabel(w, h);

    resizing_guard_ = false;
}

void Vst3EditorWindow::requestContainerResize(int width, int height) {
    if (!view_ || !attached_ || resizing_guard_) return;
    if (view_->canResize() != vst3::kResultTrue) return;

    vst3::ViewRect vr{0, 0, std::max(1, width), std::max(1, height)};
    view_->checkSizeConstraint(&vr);
    int w = std::max(160, static_cast<int>(vr.right - vr.left));
    int h = std::max(100, static_cast<int>(vr.bottom - vr.top));

    resizing_guard_ = true;
    container_->resize(w, h);
    resize(w, h + top_bar_height_);
    vst3::ViewRect applied{0, 0, w, h};
    view_->onSize(&applied);
    updateSizeLabel(w, h);
    resizing_guard_ = false;
}

void Vst3EditorWindow::resizeEvent(QResizeEvent* event) {
    QMainWindow::resizeEvent(event);
    if (!view_ || !attached_ || resizing_guard_) return;
    if (view_->canResize() != vst3::kResultTrue) return;

    int cw = std::max(160, container_->width());
    int ch = std::max(100, container_->height());
    vst3::ViewRect vr{0, 0, cw, ch};
    view_->checkSizeConstraint(&vr);

    int nw = std::max(160, static_cast<int>(vr.right - vr.left));
    int nh = std::max(100, static_cast<int>(vr.bottom - vr.top));
    resizing_guard_ = true;
    if (nw != cw || nh != ch) {
        container_->resize(nw, nh);
        resize(nw, nh + top_bar_height_);
    }
    vst3::ViewRect final_r{0, 0, nw, nh};
    view_->onSize(&final_r);
    updateSizeLabel(nw, nh);
    resizing_guard_ = false;
}

void Vst3EditorWindow::closeEvent(QCloseEvent* event) {
    detachView();
    QMainWindow::closeEvent(event);
}

void Vst3EditorWindow::onSaveState() {
    if (!engine_) return;
    std::string target = resolved_state_path_;
    if (target.empty()) {
        QString p = QFileDialog::getSaveFileName(this, "Save VST3 State",
                                                 QString::fromStdString(slot_.id + ".vststate"),
                                                 "VST3 State (*.vststate)");
        if (p.isEmpty()) return;
        if (!p.endsWith(".vststate", Qt::CaseInsensitive)) p += ".vststate";
        target = p.toStdString();
    }
    Result r = engine_->hasFxInstance(slot_.id)
                   ? engine_->saveFxState(slot_.id, target)
                   : engine_->saveInstrumentState(slot_.id, target);
    if (!r) {
        QMessageBox::critical(this, "Save State Failed", QString::fromStdString(r.error));
    } else {
        resolved_state_path_ = target;
        emit stateSaved(QString::fromStdString(slot_.id), QString::fromStdString(target));
    }
}

void Vst3EditorWindow::onLoadState() {
    if (!engine_) return;
    QString p = QFileDialog::getOpenFileName(this, "Load VST3 State",
                                             QString::fromStdString(resolved_state_path_),
                                             "VST3 State (*.vststate);;All Files (*)");
    if (p.isEmpty()) return;
    Result r = engine_->hasFxInstance(slot_.id)
                   ? engine_->loadFxState(slot_.id, p.toStdString())
                   : engine_->loadInstrumentState(slot_.id, p.toStdString());
    if (!r) {
        QMessageBox::critical(this, "Load State Failed", QString::fromStdString(r.error));
    } else {
        resolved_state_path_ = p.toStdString();
        emit stateLoaded(QString::fromStdString(slot_.id), p);
    }
}

int Vst3EditorWindow::activeTimerCount() const {
    return plug_frame_ ? plug_frame_->activeTimerCount() : 0;
}

int Vst3EditorWindow::activeFdHandlerCount() const {
    return plug_frame_ ? plug_frame_->activeFdCount() : 0;
}

uint64_t Vst3EditorWindow::timerCallbackCount() const {
    return plug_frame_ ? plug_frame_->timerCallbacks() : 0;
}

uint64_t Vst3EditorWindow::fdCallbackCount() const {
    return plug_frame_ ? plug_frame_->fdCallbacks() : 0;
}

} // namespace ethdaw
