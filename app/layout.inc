setWindowTitle("Relay   •   G6 Desktop Chat");
resize(1040, 690);
setStyleSheet(R"(
QWidget{font:10pt 'DejaVu Sans';color:#1b324e;background:#f1f5fa;}
QLabel#title{font:bold 20pt 'DejaVu Sans';color:#163561;}
QLabel#status{background:#daf5ea;color:#09664b;padding:8px 14px;border-radius:6px;font-weight:bold;}
QLabel#caption{color:#4c6380;font-weight:bold;font-size:9pt;}
QLabel#metric{background:white;color:#18447a;border:1px solid #d9e2ee;border-radius:7px;padding:10px;font-weight:bold;}
QTabWidget::pane{border:1px solid #d8e2ee;background:white;}
QTabBar::tab{background:#e2eaf5;color:#35516e;padding:11px 17px;margin-right:3px;min-width:125px;}
QTabBar::tab:selected{background:#163561;color:white;}
QPushButton{background:#1d61c4;color:white;font-weight:bold;padding:8px 13px;border:1px solid #1d61c4;border-radius:6px;}
QPushButton#secondary{color:#17457f;background:white;border:1px solid #c7d6e9;}
QPushButton#danger{background:#a43542;border-color:#a43542;}
QPushButton#pause{background:#126e69;border-color:#126e69;}
QPushButton:hover,QPushButton#secondary:hover{background:#174984;color:white;}
QPushButton:disabled{background:#d5dfe9;color:#647d98;border:1px solid #d5dfe9;}
QAbstractItemView,QPlainTextEdit,QTextBrowser,QLineEdit,QComboBox,QSpinBox{background:white;alternate-background-color:#f4f8fc;border:1px solid #cfddeb;border-radius:5px;padding:6px;selection-background-color:#d6e9ff;selection-color:#173a67;}
QListWidget::item{padding:5px;}QListWidget::item:selected{background:#deecff;color:#174c96;}
QHeaderView::section{color:#4b6484;background:#e9f0f9;padding:3px;border:none;}
QProgressBar{text-align:center;border-radius:4px;background:#e6eef7;}QProgressBar::chunk{background:#6bd6be;}
)");
auto layout = new QVBoxLayout(this);
layout->setContentsMargins(18, 14, 18, 12);
layout->setSpacing(10);
auto title = new QLabel("Relay    /    G6");
title->setObjectName("title");
state.setObjectName("status");
pauseButton.setObjectName("pause");
pauseButton.setMinimumWidth(130);
auto demo = secondary("Start 3-user demo");
demo->setObjectName("demo");
auto header = row({title, caption("LOCAL CHAT     •     OS LAB"), demo, &state,
                   &pauseButton});
header->setStretch(1, 1);
layout->addLayout(header);
for (auto &s : stats)
  s.setObjectName("metric");
layout->addLayout(row({stats, stats + 1, stats + 2, stats + 3}));
layout->addWidget(&tabs, 1);
layout->addWidget(&notice);
notice.setTextFormat(Qt::PlainText);
notice.setWordWrap(true);
auto a = page("Server && Rooms");
auto announce = new QPushButton("Announce");
auto logs = secondary("Export log");
broadcast.setPlaceholderText("Broadcast to all rooms");
broadcast.setMaxLength(500);
stop.setObjectName("danger");
a->addLayout(row({&start, &stop, &broadcast, announce, logs}));
auto panes = new QHBoxLayout;
auto left = new QVBoxLayout;
auto right = new QVBoxLayout;
auto fault = secondary("Stop worker"), recover = secondary("Recover worker"),
     mute = secondary("Mute / unmute"), kick = secondary("Disconnect");
left->addWidget(caption("ROOMS    /    WORKER PID"));
left->addWidget(&rooms);
left->addLayout(row({fault, recover}));
right->addWidget(caption("ONLINE    /    USER @ ROOM"));
right->addWidget(&users);
right->addLayout(row({mute, kick}));
panes->addLayout(left);
panes->addLayout(right);
a->addLayout(panes, 1);
a->addWidget(caption("EVENT STREAM    /    ROUTING, HEARTBEATS & MODERATION"));
a->addWidget(&log, 1);
log.setReadOnly(true);
log.setMaximumBlockCount(1000);
connect(announce, &QPushButton::clicked, this, [this] {
  auto s = broadcast.text().trimmed().replace('\t', ' ');
  if (!s.isEmpty()) {
    supervisor(server, "ANNOUNCE\t" + s.toStdString());
    broadcast.clear();
  }
});
connect(logs, &QPushButton::clicked, this,
        [this] { saveText("server-log", log.toPlainText()); });
connect(fault, &QPushButton::clicked, this,
        [this] { moderation("FAULT", true); });
connect(recover, &QPushButton::clicked, this,
        [this] { moderation("RECOVER", true); });
connect(mute, &QPushButton::clicked, this,
        [this] { moderation("MUTE", false); });
connect(kick, &QPushButton::clicked, this,
        [this] { moderation("KICK", false); });
auto b = page("Chat");
name.setPlaceholderText("New username");
room.setPlaceholderText("Room");
name.setMaxLength(24);
room.setMaxLength(24);
b->addLayout(row({&name, caption("ROOM"), &room, &login, &join, &leave}));
current.hide();
banner.setText("Paused   /   Resume All to continue");
banner.hide();
b->addWidget(&banner);
auto area = new QHBoxLayout;
auto side = new QVBoxLayout;
auto mainChat = new QVBoxLayout;
sessions.setFixedWidth(196);
side->addWidget(caption("ACTIVE SESSIONS"));
side->addWidget(&sessions);
auto desk = secondary("Open session window");
side->addWidget(desk);
connect(desk, &QPushButton::clicked, this, [this] { openDesk(); });
search.setPlaceholderText("Search messages");
auto saveChat = secondary("Export");
mainChat->addLayout(row({&conversation, &search, saveChat}));
view.setOpenLinks(false);
mainChat->addWidget(&view, 1);
target.addItem("Current room");
text.setPlaceholderText("Write a message…");
mainChat->addLayout(row({&target, &text, &send}));
area->addLayout(side);
area->addLayout(mainChat, 1);
b->addLayout(area, 1);
connect(&sessions, &QListWidget::currentItemChanged, this,
        [this](QListWidgetItem *i) {
          if (i)
            current.setCurrentText(i->data(Qt::UserRole).toString());
        });
connect(&search, &QLineEdit::textChanged, this, [this] { render(); });
connect(saveChat, &QPushButton::clicked, this,
        [this] { saveText(qs(me()) + "-chat", view.toPlainText()); });
connect(demo, &QPushButton::clicked, this, [this] {
  if (!online || paused || !clients.empty()) {
    info("Start the server and log out existing sessions first.");
    return;
  }
  tabs.setCurrentIndex(1);
  for (auto pair : {make_pair("Mushaf", "lab"), make_pair("Abdullah", "lab"),
                    make_pair("Ahad", "files")}) {
    name.setText(pair.first);
    room.setText(pair.second);
    login.click();
  }
  current.setCurrentText("Mushaf");
  QTimer::singleShot(650, this, [this] {
    if (online && !paused && clients.count("Mushaf"))
      line(clients.at("Mushaf").in,
           "MSG\tWelcome to the OS lab. Can you see this in #lab?");
  });
});
auto f = page("Transfers");
auto batch = secondary("Queue 5 samples");
f->addLayout(row({&sendingAs, batch}));
connect(batch, &QPushButton::clicked, this, [this] { demoJobs(); });
showChat();
path.setPlaceholderText("Choose a local file");
priority.addItems({"Low", "Normal", "High"});
priority.setCurrentIndex(1);
policy.addItems({"FIFO", "SJF", "Priority"});
f->addLayout(row({&path, &pick, &upload}));
f->addLayout(row({caption("TO"), &to, caption("JOB PRIORITY"), &priority,
                  caption("QUEUE POLICY"), &policy}));
setupTable(files, {"File", "Route", "Bytes", "Progress", "Status", "Priority",
                   "SHA-256", "Wait (ms)"});
files.verticalHeader()->setDefaultSectionSize(40);
f->addWidget(&files, 1);
auto hold = secondary("Hold"), resume = secondary("Resume"),
     abort = secondary("Cancel"), check = secondary("Verify SHA-256"),
     inbox = secondary("Open inbox");
cancel.setText("Cancel oldest");
cancel.setObjectName("danger");
f->addLayout(row({hold, resume, abort, check, inbox, &cancel}));
details.setText(
    "Select a row to manage a job. Held jobs keep their worker slot.");
details.setWordWrap(true);
f->addWidget(&details);
connect(&policy, &QComboBox::currentTextChanged, this,
        [this](S s) { supervisor(service, "POLICY\t" + s.toStdString()); });
for (auto pair : {make_pair(hold, "HOLD"), make_pair(resume, "RESUME"),
                  make_pair(abort, "CANCEL")})
  connect(pair.first, &QPushButton::clicked, this, [this, pair] {
    auto key = selected();
    if (!key.empty())
      supervisor(service, string(pair.second) + "\t" + key);
  });
connect(check, &QPushButton::clicked, this, [this] { verify(); });
connect(inbox, &QPushButton::clicked, this, [this] {
  auto id = selected();
  auto user = id.empty() ? to.currentText()
                         : files.item(rows[id], 1)->text().section(" → ", 1);
  if (user.isEmpty())
    return;
  auto dir = QDir::currentPath() + "/data/inbox/" + user;
  QDir().mkpath(dir);
  QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
});
tabs.addTab(&inspector, "Process monitor");
tabs.addTab(&lab, "Algorithm lab");
connect(&tabs, &QTabWidget::currentChanged, this, [this](int i) {
  if (i == 1) {
    unread[me()] = 0;
    refreshSessions();
  }
  if (i == 3)
    inspector.sample(service.pid);
});
connect(&sampling, &QTimer::timeout, this, [this, demo] {
  if (tabs.currentIndex() == 3)
    inspector.sample(service.pid);
  demo->setEnabled(online && !paused && clients.empty());
  counters();
});
sampling.start(450);
counters();
