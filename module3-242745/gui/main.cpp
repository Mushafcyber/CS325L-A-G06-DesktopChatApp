#include "../common.hpp"
#include <QApplication>
#include <QBoxLayout>
#include <QComboBox>
#include <QFileDialog>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QTabWidget>
#include <QTableWidget>
#include <QTime>
#include <QTimer>
using S = QString;
S qs(const string &s) { return S::fromStdString(s); }
struct Window : QWidget {
  QTabWidget tabs;
  QLabel sendingAs;
  QLabel state{"Starting"}, banner, notice{"Starting local services…"};
  QPushButton pauseButton{"Pause All"}, start{"Start"}, stop{"Stop"},
      login{"Log in"}, leave{"Leave && log out"}, join{"Join room"},
      send{"Send"}, pick{"Browse…"}, upload{"Send file"},
      cancel{"Cancel oldest active"};
  QLineEdit name, room{"lab"}, text, path;
  QComboBox current, to;
  QListWidget rooms, users;
  QPlainTextEdit log, view;
  QTableWidget files{0, 5};
  Child server, service;
  map<string, Child> clients;
  map<string, QStringList> history;
  map<string, int> rows;
  map<string, string> locations;
  bool paused = false, online = false, available = false;
  QTimer timer;
  long long sequence = QDateTime::currentMSecsSinceEpoch();
  string me() { return current.currentText().toStdString(); }
  void info(S s) {
    notice.setText(s);
    log.appendPlainText(QTime::currentTime().toString("HH:mm:ss  ") + s);
  }
  void showChat() {
    sendingAs.setText(me().empty() ? "Log in on the Chat tab to send a file"
                                   : "Sending as " + qs(me()) +
                                         "   /   Switch users on the Chat tab");
    view.setPlainText(history[me()].join("\n"));
    view.moveCursor(QTextCursor::End);
    if (locations.count(me()))
      room.setText(qs(locations[me()]));
  }
  void push(string user, S s) {
    auto &h = history[user];
    h << s;
    if (h.size() > 500)
      h.removeFirst();
    if (user == me())
      view.appendPlainText(s);
  }
  void command(string s) {
    if (!clients.count(me())) {
      info("Log in on the Chat tab first.");
      return;
    }
    if (!line(clients.at(me()).in, s))
      info("Could not queue command. Check length or connection.");
  }
  void launchServer() {
    if (server.pid > 0 || !available)
      return;
    server = spawnChild({"./chat_server"}, service.pid);
    info("Starting server…");
  }
  void toggle() {
    if (service.pid < 1)
      return;
    if (killpg(service.pid, paused ? SIGCONT : SIGSTOP)) {
      info("Process group unavailable");
      return;
    }
    paused = !paused;
    pauseButton.setText(paused ? "Resume All" : "Pause All");
    banner.setVisible(paused);
    info(paused ? "Paused • process group stopped"
                : "Resumed • process group continued");
    refresh();
  }
  void refresh() {
    state.setText(paused ? "Paused" : online ? "Running" : "Offline");
    tabs.setEnabled(!paused);
    pauseButton.setEnabled(available);
    start.setEnabled(available && server.pid < 0);
    stop.setEnabled(online);
    login.setEnabled(online);
    for (auto b : {&send, &leave, &join, &upload})
      b->setEnabled(online && clients.count(me()));
  }
  void onEvent(string key, string s) {
    auto v = split(s);
    if (v.empty())
      return;
    if (v[0] == "READY") {
      if (key == "#files") {
        available = true;
        launchServer();
      }
      if (key == "#server") {
        online = true;
        info("Server ready • log in on the Chat tab");
      }
      return;
    }
    if (v[0] == "ERROR" && v.size() > 1) {
      info(qs(v[1]));
      return;
    }
    if (v[0] == "XFER" && v.size() == 8) {
      if (!rows.count(v[1])) {
        int i = files.rowCount();
        rows[v[1]] = i;
        files.insertRow(i);
        for (int k = 0; k < 5; k++)
          files.setItem(i, k, new QTableWidgetItem);
        files.setCellWidget(i, 3, new QProgressBar);
      }
      int i = rows[v[1]];
      files.item(i, 0)->setText(qs(v[4]));
      files.item(i, 1)->setText(qs(v[2] + " → " + v[3]));
      files.item(i, 2)->setText(qs(v[5] + " / " + v[6]));
      static_cast<QProgressBar *>(files.cellWidget(i, 3))
          ->setValue(v[7] == "Complete"
                         ? 100
                         : min(99, int(100.0 * atoll(v[5].c_str()) /
                                       max(1LL, atoll(v[6].c_str())))));
      files.item(i, 4)->setText(qs(v[7]));
      return;
    }
    if (key == "#server") {
      if (v[0] == "USERS") {
        auto old = to.currentText();
        users.clear();
        to.clear();
        locations.clear();
        for (size_t i = 1; i < v.size(); i++) {
          auto u = qs(v[i]).section('@', 0, 0);
          users.addItem(qs(v[i]));
          to.addItem(u);
          locations[u.toStdString()] = qs(v[i]).section('@', 1).toStdString();
        }
        if (to.findText(old) >= 0)
          to.setCurrentText(old);
      } else if (v[0] == "ROOMS") {
        rooms.clear();
        for (size_t i = 1; i < v.size(); i++)
          rooms.addItem(qs(v[i]));
      } else
        log.appendPlainText(qs(s).replace("\t", "   "));
      return;
    }
    if (v[0] == "CHAT" && v.size() == 4)
      push(key, qs("[" + v[1] + "]  " + v[2] + "   " + v[3]));
    if (v[0] == "INFO" && v.size() == 2) {
      push(key, "• " + qs(v[1]));
      if (key == me())
        info(qs(key) + "   /   " + qs(v[1]));
    }
    if (v[0] == "DISCONNECTED")
      info(qs(key) + " disconnected");
  }
  bool drain(Child &c, string key) {
    if (c.pid <= 0)
      return false;
    for (int i = 0; i < 32 && ready(c.out, 0); i++)
      if (!c.reader.readSome(c.out, [&](string s) { onEvent(key, s); }))
        break;
    if (waitpid(c.pid, nullptr, WNOHANG) <= 0)
      return false;
    ::close(c.in);
    ::close(c.out);
    c = {};
    return true;
  }
  void pollChildren() {
    if (interrupted) {
      close();
      return;
    }
    if (drain(service, "#files")) {
      available = false;
      info("File service stopped. Close and restart the app.");
    }
    if (drain(server, "#server")) {
      online = false;
      rooms.clear();
      users.clear();
      to.clear();
      info("Disconnected • server stopped");
      for (auto &[u, c] : clients)
        kill(c.pid, SIGINT);
    }
    for (auto i = clients.begin(); i != clients.end();) {
      if (drain(i->second, i->first)) {
        int k = current.findText(qs(i->first));
        i = clients.erase(i);
        current.removeItem(k);
      } else
        ++i;
    }
    refresh();
  }
  static QHBoxLayout *row(initializer_list<QWidget *> widgets) {
    auto h = new QHBoxLayout;
    for (auto w : widgets)
      h->addWidget(w);
    return h;
  }
  QVBoxLayout *page(S title) {
    auto w = new QWidget;
    tabs.addTab(w, title);
    auto l = new QVBoxLayout(w);
    l->setContentsMargins(20, 18, 20, 18);
    l->setSpacing(12);
    return l;
  }
  Window() {
    setWindowTitle("G6  /  Desktop Chat");
    resize(990, 680);
    setStyleSheet(R"(
 QWidget{font: 10.5pt 'DejaVu Sans';color:#19334a;background:#f3f6fa;}
 QLabel#title{font:bold 20pt 'DejaVu Sans';color:#12304a;}
 QLabel#status{color:#08766b;font-weight:bold;padding:6px;}
 QTabWidget::pane{border:1px solid #d8e1eb;}
 QTabBar::tab{background:#e2eaf1;padding:12px 26px;}
 QTabBar::tab:selected{background:#193952;color:white;}
 QPushButton{background:#116e69;color:white;font-weight:bold;padding:9px 15px;border-radius:6px;}
 QPushButton:hover{background:#095854;} QPushButton:disabled{background:#93a5b2;}
 QPlainTextEdit,QLineEdit,QListWidget,QTableWidget,QComboBox{background:white;border:1px solid #cddae4;border-radius:5px;padding:7px;}
 QHeaderView::section{background:#e6eef5;padding:6px;border:none;}
 QProgressBar{text-align:center;background:#d7e4ed;} QProgressBar::chunk{background:#69cfc1;}
 )");
    auto layout = new QVBoxLayout(this);
    layout->setContentsMargins(22, 18, 22, 18);
    layout->setSpacing(14);
    auto title = new QLabel("Desktop Chat   /   G6");
    title->setObjectName("title");
    state.setObjectName("status");
    auto header = row({title, &state, &pauseButton});
    header->setStretch(0, 1);
    layout->addLayout(header);
    layout->addWidget(&tabs);
    layout->addWidget(&notice);
    notice.setTextFormat(Qt::PlainText);
    notice.setWordWrap(true);
    auto a = page("01   Server && Rooms");
    a->addLayout(row({new QLabel("Local server"), &start, &stop}));
    a->addLayout(row({new QLabel("Rooms   /   worker PID"),
                      new QLabel("Online   /   user@room")}));
    a->addLayout(row({&rooms, &users}));
    a->addWidget(new QLabel("Live log"));
    a->addWidget(&log, 2);
    log.setReadOnly(true);
    log.setMaximumBlockCount(1000);
    auto b = page("02   Chat");
    name.setPlaceholderText("New username");
    room.setPlaceholderText("Room");
    name.setMaxLength(24);
    room.setMaxLength(24);
    b->addLayout(
        row({&name, &login, new QLabel("Active user"), &current, &leave}));
    b->addLayout(row({new QLabel("Room"), &room, &join}));
    banner.setText("Paused   /   Resume All to continue chatting");
    banner.hide();
    b->addWidget(&banner);
    view.setReadOnly(true);
    view.setMaximumBlockCount(500);
    b->addWidget(&view);
    text.setPlaceholderText("Message the current room");
    b->addLayout(row({&text, &send}));
    auto f = page("03   Files");
    f->addWidget(&sendingAs);
    showChat();
    path.setPlaceholderText("Choose a local file");
    f->addLayout(row({&path, &pick}));
    f->addLayout(row({new QLabel("Recipient"), &to, &upload, &cancel}));
    files.setHorizontalHeaderLabels(
        {"File", "Route", "Bytes", "Progress", "Status"});
    files.setEditTriggers(QAbstractItemView::NoEditTriggers);
    files.horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    files.verticalHeader()->setDefaultSectionSize(44);
    f->addWidget(&files);
    f->addWidget(new QLabel("Inbox   /   " + QDir::currentPath() +
                            "/data/inbox/<user>"));
    connect(&pauseButton, &QPushButton::clicked, [this] { toggle(); });
    connect(&start, &QPushButton::clicked, [this] { launchServer(); });
    connect(&stop, &QPushButton::clicked, [this] {
      if (server.pid > 0)
        kill(server.pid, SIGINT);
    });
    connect(&login, &QPushButton::clicked, [this] {
      auto u = name.text().trimmed().toStdString(),
           r = room.text().trimmed().toStdString();
      if (!valid(u) || !valid(r) || clients.count(u)) {
        info("Use a unique username and a room with 1–24 letters, digits, - or "
             "_.");
        return;
      }
      auto c = spawnChild({"./chat_client", u, r}, service.pid);
      fcntl(c.in, F_SETFL, O_NONBLOCK);
      clients[u] = c;
      current.addItem(qs(u));
      current.setCurrentText(qs(u));
      name.clear();
      refresh();
    });
    connect(&current, &QComboBox::currentTextChanged, [this] { showChat(); });
    connect(&leave, &QPushButton::clicked, [this] {
      if (clients.count(me()))
        kill(clients.at(me()).pid, SIGINT);
    });
    connect(&join, &QPushButton::clicked, [this] {
      auto r = room.text().trimmed().toStdString();
      if (valid(r))
        command("JOIN\t" + r);
      else
        info("Invalid room name");
    });
    connect(&send, &QPushButton::clicked, [this] {
      auto s = text.text().trimmed().replace('\t', ' ').toStdString();
      if (s.empty() || s.size() > 3000) {
        info("Enter 1–3000 bytes of text.");
        return;
      }
      command("MSG\t" + s);
      text.clear();
    });
    connect(&text, &QLineEdit::returnPressed, &send, &QPushButton::click);
    connect(&pick, &QPushButton::clicked, [this] {
      auto s = QFileDialog::getOpenFileName(this, "Select file");
      if (!s.isEmpty())
        path.setText(s);
    });
    connect(&upload, &QPushButton::clicked, [this] {
      auto p = QFileInfo(path.text()).absoluteFilePath().toStdString();
      if (to.currentText().isEmpty() || !QFileInfo(path.text()).isFile() ||
          p.find_first_of("\t\r\n") != string::npos || p.size() > 3000) {
        info("Choose a file and recipient. Avoid tabs and newlines in paths.");
        return;
      }
      command("FILE\t" + to.currentText().toStdString() + "\t" +
              to_string(10000000 + (++sequence)) + "\t" + p);
    });
    connect(&cancel, &QPushButton::clicked, [this] {
      if (service.pid > 0)
        kill(service.pid, SIGUSR1);
    });
    service = spawnChild({"./file_service"}, 0);
    refresh();
    connect(&timer, &QTimer::timeout, [this] { pollChildren(); });
    timer.start(30);
  }
  ~Window() {
    timer.stop();
    if (paused && service.pid > 0)
      killpg(service.pid, SIGCONT);
    auto finish = [](Child &c) {
      if (c.pid > 0) {
        kill(c.pid, SIGINT);
        ::close(c.in);
        ::close(c.out);
        reap(c.pid);
      }
    };
    for (auto &[u, c] : clients)
      finish(c);
    finish(server);
    finish(service);
  }
};
int main(int argc, char **argv) {
  setup();
  QApplication app(argc, argv);
  QDir::setCurrent(QCoreApplication::applicationDirPath());
  Window w;
  w.show();
  if (app.arguments().contains("--walkthrough")) {
    auto snap = [&w](S name) { w.grab().save(name + ".png"); };
    QTimer::singleShot(500, [&] {
      w.tabs.setCurrentIndex(1);
      w.name.setText("ali");
      w.login.click();
    });
    QTimer::singleShot(850, [&] {
      w.name.setText("sara");
      w.login.click();
    });
    QTimer::singleShot(1100, [&] {
      w.text.setText("hello");
      w.send.click();
    });
    QTimer::singleShot(1350, [&] {
      w.current.setCurrentText("ali");
      w.text.setText("Hi Sara, I will send the lab file.");
      w.send.click();
    });
    QTimer::singleShot(1650, [&, snap] {
      snap("chat");
      w.tabs.setCurrentIndex(0);
    });
    QTimer::singleShot(1850, [&, snap] {
      snap("server");
      w.tabs.setCurrentIndex(2);
      w.path.setText("lab.bin");
      w.to.setCurrentText("sara");
      w.upload.click();
    });
    QTimer::singleShot(2750, [&, snap] {
      snap("files");
      w.pauseButton.click();
    });
    QTimer::singleShot(3100, [&] { w.pauseButton.click(); });
    QTimer::singleShot(5500, [&] {
      app.exit(w.files.rowCount() == 1 &&
                       w.files.item(0, 4)->text() == "Complete"
                   ? 0
                   : 1);
    });
  }
  if (app.arguments().contains("--smoke")) {
    QTimer::singleShot(400, [&] {
      w.tabs.setCurrentIndex(1);
      w.name.setText("demo1");
      w.login.click();
    });
    QTimer::singleShot(700, [&] {
      w.name.setText("demo2");
      w.login.click();
    });
    QTimer::singleShot(1000, [&] {
      w.text.setText("hello");
      w.send.click();
    });
    QTimer::singleShot(1400, [&] {
      w.current.setCurrentText("demo1");
      w.pauseButton.click();
    });
    QTimer::singleShot(1700, [&] {
      bool ok = w.paused && w.view.toPlainText().contains("demo2   hello");
      w.pauseButton.click();
      app.exit(ok ? 0 : 1);
    });
  }
  return app.exec();
}
