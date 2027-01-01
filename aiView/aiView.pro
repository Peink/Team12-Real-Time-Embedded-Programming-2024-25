QT += core gui widgets
CONFIG += c++17 lrelease embed_translations
LIBS += -lzmq

SOURCES += data.cpp main.cpp mainwindow.cpp zmq_subscriber.cpp viewer_test.cpp
HEADERS += data.hpp mainwindow.h zmq_subscriber.hpp ../mutex/modules/camera/video_packet.hpp \
           ../mutex/modules/camera/capture_timing.hpp
FORMS += mainwindow.ui
TRANSLATIONS += aiView_en_US.ts

qnx: target.path = /tmp/$${TARGET}/bin
else: unix:!android: target.path = /opt/$${TARGET}/bin
!isEmpty(target.path): INSTALLS += target
