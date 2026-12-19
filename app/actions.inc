// Window helpers for per-session views, moderation and transfer controls.
QComboBox target, priority, policy;
QLineEdit search, broadcast;
QListWidget sessions;
QLabel stats[4], conversation, details;
Inspector inspector;
Lab lab;
map<string, int> unread;
map<string, string> status;
map<string, S> sources, levels;
vector<string> ids;
int messageCount = 0;
QTimer sampling;
void counters() {
  int busy = 0, waiting = 0;
  for (auto &p : status) {
    auto v = p.second;
    busy += v == "Sending" || v == "Held";
    waiting += v == "Queued";
  }
  stats[0].setText(S("ONLINE     %1").arg(users.count()));
  stats[1].setText(S("ROOMS     %1").arg(rooms.count()));
  stats[2].setText(S("MESSAGES     %1").arg(messageCount));
  stats[3].setText(
      S("TRANSFERS     %1 / 2     •     %2 queued").arg(busy).arg(waiting));
}
void refreshSessions() {
  QSignalBlocker blocker(&sessions);
  sessions.clear();
  for (auto &[u, c] : clients) {
    auto item = new QListWidgetItem(
        qs(u) + (unread[u] ? "   •  " + S::number(unread[u]) + " new" : "") +
            "\n# " + (locations.count(u) ? qs(locations[u]) : "connecting"),
        &sessions);
    item->setData(Qt::UserRole, qs(u));
    item->setSizeHint(QSize(160, 50));
    if (u == me())
      sessions.setCurrentItem(item);
  }
}
void render() {
  S html;
  auto key = me();
  auto filter = search.text().trimmed();
  conversation.setText(key.empty() ? "Log in to start a conversation"
                                   : qs(key) + "    /    " +
                                         (locations.count(key)
                                              ? "# " + qs(locations[key])
                                              : "connecting") +
                                         "    •    Session history");
  for (auto &line : history[key]) {
    if (!line.contains(filter, Qt::CaseInsensitive))
      continue;
    auto head = line.section('\t', 0, 0), body = line.section('\t', 1);
    auto color = head.contains("Direct")      ? "#7244bc"
                 : head.contains("Broadcast") ? "#ae4f18"
                                              : "#1262ac";
    html +=
        "<p style='margin:7px 0;background-color:#f0f5fb'><span style='color:" +
        S(color) + ";font-weight:600'>" + head.toHtmlEscaped() +
        "</span><br/>" + body.toHtmlEscaped() + "</p>";
  }
  if (html.isEmpty())
    html = filter.isEmpty() ? "<p style='color:#657c97'>Messages and "
                              "announcements appear here.</p>"
                            : "No matching messages.";
  view.setHtml(html);
  view.moveCursor(QTextCursor::End);
}
void restore(string u) {
  if (history.count(u))
    return;
  QFile f("data/history/" + qs(u) + ".txt");
  if (!f.open(QIODevice::ReadOnly))
    return;
  if (f.size() > 2000000) {
    f.seek(f.size() - 2000000);
    f.readLine();
  }
  auto lines = f.readAll().split('\n');
  for (auto raw : lines.mid(max(0, lines.size() - 501))) {
    auto v = split(raw.toStdString());
    if (v.size() < 3)
      continue;
    auto time = qs(v[0]);
    if (v[1] == "CHAT" && v.size() == 5)
      history[u] << time + qs("   #" + v[2] + "   " + v[3] + "\t" + v[4]);
    if (v[1] == "DM" && v.size() == 5)
      history[u] << time +
                        qs("   Direct   " + v[2] + " → " + v[3] + "\t" + v[4]);
    if (v[1] == "NOTICE")
      history[u] << time + "   Broadcast\t" + qs(v[2]);
  }
}
void push(string user, S s) {
  auto &h = history[user];
  if (!s.contains('\t'))
    s = "System\t" + s;
  h << QTime::currentTime().toString("HH:mm:ss") + "    " + s;
  if (h.size() > 500)
    h.removeFirst();
  syncDesk(user);
  if (user == me())
    render();
  if (user != me() || tabs.currentIndex() != 1) {
    unread[user]++;
    refreshSessions();
  }
}
void saveText(S base, S data) {
  auto dest = QFileDialog::getSaveFileName(this, "Export", base + ".txt");
  if (dest.isEmpty())
    return;
  QSaveFile out(dest);
  auto buf = data.toUtf8();
  info(out.open(QIODevice::WriteOnly) && out.write(buf) == buf.size() &&
               out.commit()
           ? "Export saved"
           : "Export failed");
}
void supervisor(Child &child, string msg) {
  if (child.pid <= 0 || !line(child.in, msg))
    info("Control channel unavailable");
}
void moderation(string op, bool roomAction) {
  auto item = roomAction ? rooms.currentItem() : users.currentItem();
  if (!item) {
    info(roomAction ? "Select a room first." : "Select a user first.");
    return;
  }
  auto key = item->text().section(roomAction ? ' ' : '@', 0, 0);
  supervisor(server, op + "\t" + key.toStdString());
}
string selected() {
  int i = files.currentRow();
  if (i < 0 || i >= int(ids.size())) {
    info("Select a transfer first.");
    return "";
  }
  return ids[i];
}
void verify() {
  auto id = selected();
  if (id.empty() || status[id] != "Complete") {
    info("Select a completed transfer.");
    return;
  }
  int i = rows[id];
  auto dest = "data/inbox/" + files.item(i, 1)->text().section(" → ", 1) + "/" +
              files.item(i, 0)->text();
  auto p = new QProcess(this);
  details.setText("Computing SHA-256…");
  connect(p, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
          this, [this, p, i](int rc, QProcess::ExitStatus) {
            auto list = p->readAllStandardOutput().split('\0');
            bool same = !rc && list.size() >= 2 && list[0].size() >= 64 &&
                        list[0].left(64) == list[1].left(64);
            files.item(i, 6)->setText(rc     ? "Read error"
                                      : same ? "Verified"
                                             : "Mismatch");
            details.setText(rc     ? "Cannot read both files"
                            : same ? "SHA-256 matches   " +
                                         S::fromLatin1(list[0].left(64))
                                   : "Content differs from source");
            p->deleteLater();
          });
  p->start("sha256sum", QStringList{"-z", "--", sources[id], dest});
}

struct Desk {
  QWidget *win;
  QPlainTextEdit *feed;
  QLineEdit *message;
  QPushButton *send;
};
map<string, Desk> desks;
void syncDesk(string u) {
  if (!desks.count(u))
    return;
  auto &d = desks.at(u);
  d.win->setWindowTitle("Relay   /   " + qs(u) + "     #" + qs(locations[u]));
  d.feed->setPlainText(history[u].join("\n\n").replace("\t", "\n"));
  d.feed->moveCursor(QTextCursor::End);
}
void openDesk() {
  auto u = me();
  if (!clients.count(u))
    return;
  if (!desks.count(u)) {
    auto win = new QWidget(this, Qt::Window);
    win->resize(425, 440);
    auto col = new QVBoxLayout(win);
    auto feed = new QPlainTextEdit;
    feed->setReadOnly(true);
    auto msg = new QLineEdit;
    msg->setPlaceholderText("Message current room");
    auto submit = new QPushButton("Send");
    col->addWidget(caption(qs(u) + "    /    LIVE ROOM SESSION"));
    col->addWidget(feed);
    col->addLayout(row({msg, submit}));
    desks[u] = {win, feed, msg, submit};
    connect(msg, &QLineEdit::returnPressed, submit, &QPushButton::click);
    connect(submit, &QPushButton::clicked, win, [this, u, msg] {
      auto s = msg->text().trimmed().replace('\t', ' ').toStdString();
      if (!paused && clients.count(u) && !s.empty() && s.size() <= 3000 &&
          line(clients.at(u).in, "MSG\t" + s))
        msg->clear();
    });
  }
  syncDesk(u);
  desks.at(u).win->show();
  desks.at(u).win->raise();
}
void closeEvent(QCloseEvent *e) override {
  for (auto &[u, d] : desks)
    d.win->hide();
  QWidget::closeEvent(e);
}
void demoJobs() {
  if (!clients.count(me()) || to.currentText().isEmpty()) {
    info("Log in and select a recipient first.");
    return;
  }
  QDir().mkpath("data/samples");
  auto old = path.text();
  auto prev = priority.currentIndex();
  int i = 0;
  for (auto job : {make_pair(8, 1), make_pair(10, 1), make_pair(5, 0),
                   make_pair(3, 2), make_pair(1, 1)}) {
    S file = S("data/samples/job-%1-%2MiB.bin").arg(++i).arg(job.first);
    QFile sample(file);
    if (!sample.exists()) {
      if (!sample.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
          !sample.resize(job.first * 1048576)) {
        info("Could not create demo files");
        break;
      }
      sample.write("Relay / G6 sample");
      sample.close();
    }
    path.setText(file);
    priority.setCurrentIndex(job.second);
    upload.click();
  }
  path.setText(old);
  priority.setCurrentIndex(prev);
}
