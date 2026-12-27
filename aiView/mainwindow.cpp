#include "mainwindow.h"

#include <QDateTime>
#include <QPixmap>
#include <QRunnable>
#include <QVBoxLayout>

#include <utility>

#include "ui_mainwindow.h"

MainWindow::MainWindow(QWidget* parent, VideoEndpoints endpoints)
    : QMainWindow(parent), ui(std::make_unique<Ui::MainWindow>()),
      receiver_(std::move(endpoints)) {
  ui->setupUi(this);
  setWindowTitle(tr("Smart lock camera"));
  ui->menubar->hide();
  auto* layout = new QVBoxLayout(ui->centralwidget);
  ui->PictureView->setMinimumSize(640, 480);
  ui->PictureView->setAlignment(Qt::AlignCenter);
  ui->PictureView->setText(tr("Waiting for camera"));
  ui->pushButton->setEnabled(false);
  ui->pushButton->setText(tr("Save picture"));
  layout->addWidget(ui->PictureView);
  layout->addWidget(ui->pushButton);
  adjustSize();

  saves_.setMaxThreadCount(1);
  connect(&refresh_, &QTimer::timeout, this, &MainWindow::displayLatest);
  refresh_.start(16);
}

MainWindow::~MainWindow() {
  refresh_.stop();
  receiver_.stop();
  saves_.waitForDone();
}

void MainWindow::displayLatest() {
  const auto next = receiver_.take();
  if (next.image.isNull()) {
    if (!image_.isNull() && frameAge_.elapsed() > 2000) {
      image_ = QImage();
      ui->PictureView->setText(tr("Waiting for camera"));
      ui->pushButton->setEnabled(false);
      remaining_ = 0;
    }
    return;
  }
  frameAge_.start();
  image_ = next.image;
  ui->PictureView->setPixmap(QPixmap::fromImage(image_));
  ui->pushButton->setEnabled(true);
  if (next.capture) remaining_ = 10;
  if (remaining_ > 0) {
    --remaining_;
    on_pushButton_clicked();
  }
}

void MainWindow::on_pushButton_clicked() {
  if (image_.isNull()) return;
  if (pending_ >= 10) {
    statusBar()->showMessage(tr("Picture queue full"), 3000);
    return;
  }
  const auto stamp = QDateTime::currentDateTimeUtc().toString("yyyyMMdd-HHmmss-zzz");
  const auto name = QString("picture-%1-%2.png").arg(stamp).arg(++fileNumber_);
  ++pending_;
  saves_.start(QRunnable::create([this, image = image_, name] {
    const bool saved = image.save(name, "PNG");
    QMetaObject::invokeMethod(this, [this, name, saved] {
      --pending_;
      statusBar()->showMessage(saved ? tr("Saved %1").arg(name)
                                     : tr("Cannot save %1").arg(name), 3000);
    }, Qt::QueuedConnection);
  }));
}
