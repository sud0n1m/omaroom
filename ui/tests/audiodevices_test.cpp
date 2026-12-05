#include "audiodevices.h"
#include <QtTest>

using omaroom::AudioDeviceChange;
using omaroom::describeAudioDevice;

class AudioDevicesTest : public QObject {
  Q_OBJECT
 private slots:
  // Representative SDK device names and PipeWire node ids.
  void labels_data() {
    QTest::addColumn<QString>("id");
    QTest::addColumn<QString>("name");
    QTest::addColumn<bool>("input");
    QTest::addColumn<QString>("display");
    QTest::addColumn<QString>("detail");
    QTest::addColumn<bool>("hidden");
    QTest::addColumn<QString>("group");
    QTest::newRow("wave-in") << "alsa_input.usb-Elgato_Elgato_Wave_XLR_MK.2_00000000000001-00.analog-stereo"
      << "Elgato Wave XLR MK.2 Analog Stereo" << true << "Elgato Wave XLR MK.2" << "Analog Stereo · USB" << false << "";
    QTest::newRow("wave-mono-virtual") << "wavexlr-source" << "Elgato Wave XLR Mono" << true
      << "Elgato Wave XLR" << "Mono · virtual" << false << "";
    QTest::newRow("obsbot") << "alsa_input.usb-Remo_Tech_Co.__Ltd._OBSBOT_Meet_2-02.analog-stereo"
      << "OBSBOT Meet 2 Analog Stereo" << true << "OBSBOT Meet 2" << "Analog Stereo · USB" << false << "";
    QTest::newRow("laptop-mic") << "alsa_input.pci-0000_00_1f.3-platform-sof_sdw.HiFi__Mic__source"
      << "Core Ultra Processors (Series 3) HD Audio Microphones" << true << "Laptop microphones" << "Core Ultra HD Audio" << false << "";
    QTest::newRow("tuned-speakers") << "omarchy_speaker_tuning" << "Laptop Speakers" << false
      << "Laptop speakers" << "Omarchy speaker tuning" << false << "";
    QTest::newRow("null-sink") << "null-sink-for-wavexlr-source" << "Null Sink For WaveXLR Source - do not use" << false
      << "Null Sink For WaveXLR Source - do not use" << "virtual" << true << "";
    QTest::newRow("headphones") << "alsa_output.pci-0000_00_1f.3-platform-sof_sdw.HiFi__Headphones__sink"
      << "Core Ultra Processors (Series 3) HD Audio Headphones" << false << "Laptop headphones" << "Core Ultra HD Audio · jack" << false << "";
    QTest::newRow("hdmi") << "alsa_output.pci-0000_00_1f.3-platform-sof_sdw.HiFi__HDMI2__sink"
      << "Core Ultra Processors (Series 3) HD Audio HDMI / DisplayPort 2 Output" << false
      << "HDMI / DisplayPort 2 Output" << "Core Ultra HD Audio" << false << "hdmi";
    QTest::newRow("airpods") << "bluez_input.AA_BB_CC_DD_EE_FF" << "Alex’s AirPods Pro 2" << true
      << "Alex’s AirPods Pro 2" << "Bluetooth" << false << "";
    QTest::newRow("monitor") << "alsa_output.usb-x.analog-stereo.monitor" << "Monitor of Elgato Wave XLR MK.2 Analog Stereo" << true
      << "Monitor of Elgato Wave XLR MK.2" << "Analog Stereo · USB" << true << "";
    QTest::newRow("same-as-system") << "wavexlr-sink" << "Same as System (WaveXLR Sink)" << false
      << "Same as System (WaveXLR Sink)" << "virtual" << true << "";
  }
  void labels() {
    QFETCH(QString, id); QFETCH(QString, name); QFETCH(bool, input);
    QFETCH(QString, display); QFETCH(QString, detail); QFETCH(bool, hidden); QFETCH(QString, group);
    const auto label = describeAudioDevice(id, name, input);
    QCOMPARE(label.displayName, display);
    QCOMPARE(label.detail, detail);
    QCOMPARE(label.hidden, hidden);
    QCOMPARE(label.group, group);
  }
  void changes() {
    using L = std::vector<zc::AudioDevice>;
    const zc::AudioDevice wave{"wave", "Elgato Wave XLR MK.2 Analog Stereo", true};
    const zc::AudioDevice laptop{"laptop", "Laptop", false};
    const L docked{wave, laptop};
    const L undocked{{"laptop", "Laptop", true}};
    // First list and SDK-not-ready lists never toast.
    QCOMPARE(omaroom::audioDeviceChange({}, docked, "wave", true).kind, AudioDeviceChange::None);
    QCOMPARE(omaroom::audioDeviceChange(docked, {}, "wave", true).kind, AudioDeviceChange::None);
    QCOMPARE(omaroom::audioDeviceChange(docked, docked, "wave", true).kind, AudioDeviceChange::None);
    // S1: unplugged mid-call -> fallback, naming both devices.
    auto c = omaroom::audioDeviceChange(docked, undocked, "wave", true);
    QCOMPARE(c.kind, AudioDeviceChange::Fallback);
    QCOMPARE(c.id, QString("wave")); QCOMPARE(c.otherId, QString("laptop"));
    // S2: preferred returns (core switched back) -> Returned with Undo target.
    c = omaroom::audioDeviceChange(undocked, docked, "wave", true);
    QCOMPARE(c.kind, AudioDeviceChange::Returned);
    QCOMPARE(c.id, QString("wave")); QCOMPARE(c.otherId, QString("laptop"));
    // Same without a saved preference, when core reselected it itself.
    QCOMPARE(omaroom::audioDeviceChange(undocked, docked, "", true).kind, AudioDeviceChange::Returned);
    // S2: a new non-preferred device is offered, never selected for the user.
    const L withHeadset{wave, laptop, {"bluez_input.x", "Jabra Evolve2 65", false}};
    c = omaroom::audioDeviceChange(docked, withHeadset, "wave", true);
    QCOMPARE(c.kind, AudioDeviceChange::Arrived);
    QCOMPARE(c.id, QString("bluez_input.x"));
    // Docking noise: HDMI outputs and "do not use" sinks are not offered.
    const L speakers{{"omarchy_speaker_tuning", "Laptop Speakers", true}};
    const L docking{{"omarchy_speaker_tuning", "Laptop Speakers", true},
      {"null-sink-for-wavexlr-source", "Null Sink For WaveXLR Source - do not use", false},
      {"alsa_output.pci-0000_00_1f.3-platform-sof_sdw.HiFi__HDMI1__sink", "Core Ultra Processors (Series 3) HD Audio HDMI / DisplayPort 1 Output", false}};
    QCOMPARE(omaroom::audioDeviceChange(speakers, docking, "", false).kind, AudioDeviceChange::None);
  }
};
QTEST_GUILESS_MAIN(AudioDevicesTest)
#include "audiodevices_test.moc"
