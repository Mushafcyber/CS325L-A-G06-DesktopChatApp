QT += widgets
CONFIG += c++17
TARGET = desktop
DESTDIR = $$PWD/bin
SOURCES += gui/main.cpp
HEADERS += common.hpp
LIBS += -pthread
