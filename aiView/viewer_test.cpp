#include "mainwindow.h"

#include <QApplication>
#include <QDir>
#include <QLabel>
#include <QPixmap>
#include <QPushButton>
#include <QTemporaryDir>
#include <QThread>

#include <iostream>
#include <vector>

#include "../mutex/modules/camera/video_packet.hpp"

namespace {
using namespace team12::video;

// Publish repeatedly while the subscriber handshake completes.
template <typename Action, typename Done>
bool until(Action send, Done done) {
  QElapsedTimer clock;
  clock.start();
  while (clock.elapsed() < 3000) {
    send();
    QThread::msleep(30);
    QApplication::processEvents();
    if (done()) return true;
  }
  return false;
}

void pumpFor(int milliseconds) {
  QElapsedTimer clock;
  clock.start();
  while (clock.elapsed() < milliseconds) {
    QApplication::processEvents();
    QThread::msleep(10);
  }
}

bool exercise() {
  zmq::context_t context(1);
  zmq::socket_t video(context, zmq::socket_type::pub);
  zmq::socket_t orders(context, zmq::socket_type::pub);
  for (auto* pub : {&video, &orders}) {
    pub->set(zmq::sockopt::linger, 0);
    pub->set(zmq::sockopt::sndhwm, 2);
    pub->bind("tcp://127.0.0.1:*");
  }
  const VideoEndpoints endpoints{video.get(zmq::sockopt::last_endpoint),
                                 orders.get(zmq::sockopt::last_endpoint)};
  MainWindow window(nullptr, endpoints);
  window.show();
  auto* button = window.findChild<QPushButton*>("pushButton");
  auto* label = window.findChild<QLabel*>("PictureView");
  if (!button || !label || !button->isVisible() || button->isEnabled()) return false;
  std::vector<std::uint8_t> pixels(kPixels, 0);
  std::vector<std::uint8_t> packet(kLegacySize, 0);
  std::uint16_t seq = 0;
  const auto send = [&](std::size_t size) {
    if (size == kTimedSize)
      encodeTimed(packet.data(), size, seq++, monotonicNs(), pixels.data(), pixels.size());
    else
      encode(packet.data(), size, seq++, pixels.data(), pixels.size());
    video.send(zmq::buffer(packet.data(), size), zmq::send_flags::none);
  };
  const auto displayed = [&](QColor color) {
    auto picture = label->pixmap(Qt::ReturnByValue);
    return !picture.isNull() && picture.size() == QSize(kWidth, kHeight) &&
           picture.toImage().pixelColor(0, 0) == color;
  };
  pixels[0] = 255;
  if (!until([&] { send(kLegacySize); }, [&] { return displayed(Qt::red); }))
    return false;
  pixels[0] = 0;
  pixels[1] = 255;
  if (!until([&] { send(kTimedSize); }, [&] { return displayed(Qt::green); }))
    return false;
  pixels[1] = 0;
  pixels[2] = 255;
  if (!until([&] { send(kCompactSize); }, [&] { return displayed(Qt::blue); }))
    return false;

  // Short frames and commands with trailing garbage must have no effect.
  for (int i = 0; i < 5; ++i) {
    video.send(zmq::buffer("bad", 3), zmq::send_flags::none);
    orders.send(zmq::buffer("start_capture!", 14), zmq::send_flags::none);
    QThread::msleep(30);
    QApplication::processEvents();
  }
  if (!displayed(Qt::blue)) return false;
  const auto files = [] { return QDir().entryList({"picture-*.png"}, QDir::Files); };
  if (!files().isEmpty()) return false;
  button->click();
  if (!until([] {}, [&] {
        const auto names = files();
        if (names.size() != 1) return false;
        QImage picture(names.first());
        return !picture.isNull() && picture.pixelColor(0, 0) == QColor(Qt::blue);
      })) return false;

  // Simulate a command followed by 1.5 seconds of video loss. The old
  // subscriber kept this flag until the first unrelated frame after recovery.
  for (int i = 0; i < 3; ++i) {
    orders.send(zmq::buffer(kCapture, sizeof(kCapture) - 1), zmq::send_flags::none);
    pumpFor(30);
  }
  pumpFor(1500);
  pixels[0] = 255;
  pixels[2] = 0;
  if (!until([&] { send(kCompactSize); }, [&] { return displayed(Qt::red); }))
    return false;
  pumpFor(200);
  if (files().size() != 1) return false;

  // Frame first. Keep the GUI idle while a delayed command and a newer
  // preview arrive. The saved pixels must still be those of the red target.
  const auto trigger = encodeCapture(1, seq - 1, false, kCaptureLifetimeNs);
  orders.send(zmq::buffer(trigger.data(), trigger.size()), zmq::send_flags::none);
  QThread::msleep(100);
  pixels[0] = 0;
  pixels[1] = 255;
  send(kCompactSize);
  QThread::msleep(100);
  if (!until([] {}, [&] {
        const auto names = files();
        if (names.size() < 2 || !displayed(Qt::green)) return false;
        QImage target(names[1]);
        return !target.isNull() && target.pixelColor(0, 0) == QColor(Qt::red);
      })) return false;

  // Expire the remainder of a ten-picture burst, too.
  pumpFor(1200);
  const auto before = files().size();
  pixels[1] = 0;
  pixels[2] = 255;
  if (!until([&] { send(kCompactSize); }, [&] { return displayed(Qt::blue); }))
    return false;
  pumpFor(200);
  if (files().size() != before) return false;

  // Legacy command compatibility while the stream is live.
  if (!until([&] {
        orders.send(zmq::buffer(kCapture, sizeof(kCapture) - 1), zmq::send_flags::none);
        send(kCompactSize);
      }, [&] { return files().size() > before; })) return false;
  return true;
}
}  // namespace

int viewerTest() {
  QTemporaryDir directory;
  const auto previous = QDir::currentPath();
  if (!directory.isValid() || !QDir::setCurrent(directory.path())) return 1;
  const bool ok = exercise();
  QDir::setCurrent(previous);
  if (!ok) {
    std::cerr << "Viewer loopback failed\n";
    return 1;
  }
  std::cout << "Legacy, timed and compact RGB, manual and frame-bound capture, "
               "outage recovery, burst expiry and clean exit passed\n";
  return 0;
}
