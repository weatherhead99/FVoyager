#pragma once
// Image ▸ Profile ▸ Save Current Settings as Profile… (docs/manual/profiles.md):
// writes a new profile to the user's profile folder from what is shown, with
// a preview of the TOML it will write.

#include "fv/core/Profile.h"
#include "fv/core/ProfileLayout.h"
#include "fv/core/ViewRecord.h"
#include "fv/core/World.h"

#include <QDialog>
#include <QString>
#include <QStringList>

#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class QCheckBox;
class QComboBox;
class QLineEdit;
class QPlainTextEdit;

namespace fv::app {

class SaveProfileDialog : public QDialog {
    Q_OBJECT

public:
    /// What the window knows about the file shown.
    struct Input {
        QString fileName;                                    ///< without its folder
        std::vector<std::pair<QString, QString>> keywords;   ///< primary-header keywords to match on, and their values
        const fv::Profile* profile = nullptr;                ///< the file's profile, if any
        fv::ViewRecord record;                               ///< what is shown (trims, turns, hidden layers)
        std::optional<fv::LinearWorld> world;                ///< a world map set by hand on the mosaic
        QStringList hdus;                                    ///< one line per image HDU, for the layout sketch
        std::filesystem::path folder;                        ///< where to write it
    };

    explicit SaveProfileDialog(Input input, QWidget* parent = nullptr);

    /// The id of the profile written, after accept().
    const std::string& savedId() const { return savedId_; }

    void accept() override;

private:
    fv::ProfileDraft draft() const;
    QString text() const;
    void updatePreview();

    Input in_;
    QLineEdit* name_ = nullptr;
    QLineEdit* id_ = nullptr;
    QLineEdit* description_ = nullptr;
    QComboBox* match_ = nullptr;
    QCheckBox* base_ = nullptr;
    QCheckBox* trims_ = nullptr;
    QCheckBox* turns_ = nullptr;
    QCheckBox* hidden_ = nullptr;
    QCheckBox* world_ = nullptr;
    QPlainTextEdit* preview_ = nullptr;
    bool idEdited_ = false;
    std::string savedId_;
};

} // namespace fv::app
