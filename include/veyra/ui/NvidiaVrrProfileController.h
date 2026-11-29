#pragma once
#include "veyra/gfx/NvidiaVrrProfile.h"
#include <QObject>
#include <QString>
#include <filesystem>

namespace veyra::ui {
// Explicit, one-shot setup. Independent of the VRR presentation switch;
// never called from a render thread or a polling timer.
class NvidiaVrrProfileController final : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool busy READ busy NOTIFY changed)
    Q_PROPERTY(bool canRepair READ canRepair NOTIFY changed)
    Q_PROPERTY(bool canRestore READ canRestore NOTIFY changed)
    Q_PROPERTY(QString summary READ summary NOTIFY changed)
    Q_PROPERTY(QString detail READ detail NOTIFY changed)
public:
    explicit NvidiaVrrProfileController(const std::filesystem::path& dataDirectory, QObject* parent = nullptr);
    bool busy() const { return busy_; }
    bool canRepair() const {
        if (busy_ || !readable_ || backupConflict_) return false;
        const auto plan = gfx::planVrrProfileRepair(state_);
        return plan.allowed && plan.changes();
    }
    bool canRestore() const { return !busy_ && restoreAvailable_; }
    QString summary() const;
    QString detail() const;
    Q_INVOKABLE void check();
    Q_INVOKABLE void repair();
    Q_INVOKABLE void restore();
    // WASDsense: once at start. Checks this executable's profile and, when windowed + fullscreen G-SYNC
    // is not set up and the repair is safe, runs the same Repair the settings page offers (reversible
    // with Restore). The profile is keyed by the executable's full path, so a copy in a new folder
    // starts without one; this is what the buttery setup had done by hand.
    void ensureConfigured();
signals:
    void changed();
    void notice(const QString& text, bool isError);
private:
    enum class Operation { Check, Repair, Restore };
    void run(Operation operation);
    QString executable_, backupPath_;
    gfx::VrrProfileSnapshot state_;
    gfx::VrrProfileError error_ = gfx::VrrProfileError::None;
    int driverStatus_ = 0;
    bool busy_ = false, checked_ = false, readable_ = false, restoreAvailable_ = false;
    bool backupConflict_ = false, storageError_ = false, restartRequired_ = false;
    bool ensurePending_ = false;
};
} // namespace veyra::ui
