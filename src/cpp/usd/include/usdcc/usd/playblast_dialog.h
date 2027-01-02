#pragma once

#include "usdcc/core/export.h"

#include "usdcc/usd/camera_framing.h"
#include "usdcc/usd/playblast.h"

#include <QDialog>
#include <QMap>
#include <QSize>
#include <QString>

#include <atomic>
#include <memory>
#include <optional>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QThread;

namespace usdcc::usd {

// Asks for a playblast's frames and file, and whether it is images or a video, with the video's
// format and ffmpeg's options for it (docs/done/ANIMATION.md phase 5, docs/done/VIDEO.md §1). The
// file's extension follows the choices, and they follow it. Which codecs this machine can write is
// found out in the background, and the others are then greyed, with the reason as their tooltip.
// What was accepted is what the next dialog begins with.
class USDCC_USD_UI_API PlayblastDialog : public QDialog {
    Q_OBJECT
public:
    // `viewport` is its size in pixels, for a playblast without a resolution.
    PlayblastDialog(const Stage& stage, const std::optional<Resolution>& resolution, QSize viewport, QWidget* parent = nullptr);
    ~PlayblastDialog() override;

    PlayblastOptions options() const;
    void accept() override;

Q_SIGNALS:
    // The codecs have been tried.
    void codecsKnown();

private:
    struct Codecs;  // what was found out about them

    void findCodecs();
    void browse();
    void followFile();
    void followChoice();
    void followBitrate();
    void showState();
    bool hasBitrate() const;
    // What ffmpeg's options are kept under once edited: the codec, and its quality if it has one.
    QString choice() const;
    QString defaultOptions() const;

    bool m_hasSound;
    bool m_wantsSound = true;
    bool m_isTyping = false;  // ffmpeg's options: their text is left alone
    double m_perSecond;
    QSize m_size;                       // a video's
    QString m_imageExtension;           // that of the images chosen last
    QMap<QString, QString> m_edited;    // ffmpeg's options by choice(), where they aren't usdcc's
    std::shared_ptr<Codecs> m_codecs;
    QDoubleSpinBox* m_start = nullptr;
    QDoubleSpinBox* m_end = nullptr;
    QDoubleSpinBox* m_step = nullptr;
    QLineEdit* m_file = nullptr;
    QCheckBox* m_sound = nullptr;
    QCheckBox* m_video = nullptr;
    QComboBox* m_format = nullptr;  // each item's data is the codec's name
    QComboBox* m_quality = nullptr;
    QDoubleSpinBox* m_bitrate = nullptr;
    QLineEdit* m_options = nullptr;
    QPushButton* m_reset = nullptr;
    QLabel* m_problem = nullptr;
    QPushButton* m_playblast = nullptr;
    QThread* m_thread = nullptr;
    std::shared_ptr<std::atomic<bool>> m_stopped;
};

}  // namespace usdcc::usd
