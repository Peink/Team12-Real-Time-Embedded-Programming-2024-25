#pragma once

#include <QElapsedTimer>
#include <QMainWindow>
#include <QThreadPool>
#include <QTimer>

#include <memory>

#include "data.hpp"

QT_BEGIN_NAMESPACE
namespace Ui { class MainWindow; }
QT_END_NAMESPACE

class MainWindow : public QMainWindow {
  Q_OBJECT

 public:
  explicit MainWindow(QWidget* parent = nullptr,
                      VideoEndpoints endpoints = VideoEndpoints::configured());
  ~MainWindow() override;

 private slots:
  void on_pushButton_clicked();

 private:
  void displayLatest();
  void saveImage(const QImage& image);
  std::unique_ptr<Ui::MainWindow> ui;
  VideoReceiver receiver_;
  QTimer refresh_;
  QElapsedTimer frameAge_;
  QImage image_;
  int remaining_ = 0;
  team12::video::CaptureClock::time_point captureUntil_{};
  QThreadPool saves_;
  int pending_ = 0;
  unsigned fileNumber_ = 0;
};
