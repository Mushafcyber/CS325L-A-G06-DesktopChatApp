#pragma once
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
#include <QTextStream>
#include <QTime>
#include <QTimer>
#include "../module2-242832/experiment.hpp"
#include "../module3-242745/experiment.hpp"
#include "../module1-242730/experiment.hpp"
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QPainter>
#include <QProcess>
#include <QSaveFile>
#include <QScreen>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QTextBrowser>
#include <QUrl>

inline QLabel *caption(QString text) {
  auto l = new QLabel(text);
  l->setObjectName("caption");
  return l;
}
inline QPushButton *secondary(QString title) {
  auto b = new QPushButton(title);
  b->setObjectName("secondary");
  return b;
}
inline void setupTable(QTableWidget &t, QStringList headers) {
  t.horizontalHeader()->setFixedHeight(34);t.setColumnCount(headers.size());
  t.setHorizontalHeaderLabels(headers);
  t.setSelectionBehavior(QAbstractItemView::SelectRows);
  t.setSelectionMode(QAbstractItemView::SingleSelection);
  t.setEditTriggers(QAbstractItemView::NoEditTriggers);
  t.horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
  t.setAlternatingRowColors(true);
  t.verticalHeader()->hide();
  t.verticalHeader()->setDefaultSectionSize(34);
  t.setShowGrid(false);
}
struct Plot : QWidget {
  QVector<double> a, b, x;
  QString left, right, units;
  Plot() { setMinimumHeight(165); }
  void paintEvent(QPaintEvent *) override {
    if (a.isEmpty())
      return;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(rect(), Qt::white);
    double top = max(0.001, max(*max_element(a.begin(), a.end()),
                                *max_element(b.begin(), b.end()))) *
                 1.12;
    int w = width() - 92, h = height() - 70;
    for (int i = 0; i <= 4; i++) {
      int y = 38 + h - i * h / 4;
      p.setPen(QColor("#e1e8ef"));
      p.drawLine(64, y, 64 + w, y);
      p.setPen(QColor("#52677e"));
      p.drawText(2, y - 10, 55, 20, Qt::AlignVCenter | Qt::AlignRight,
                 QString::number(top * i / 4, 'g', 3));
    }
    for (int i = 0; i < x.size(); i++) {
      int xx = 64 + i * w / (x.size() - 1);
      if (i % 2 == 0 || i == x.size() - 1) {
        p.setPen(QColor("#52677e"));
        p.drawText(xx - 21, h + 44, 42, 20, Qt::AlignCenter,
                   QString::number(x[i]));
      }
    }
    for (int k = 0; k < 2; k++) {
      auto &v = k ? b : a;
      QColor ink(k ? "#c35923" : "#1866cd");
      p.setPen(QPen(ink, 2.5));
      p.setBrush(ink);
      int pos = 65 + k * 185;
      p.drawEllipse(QPoint(pos, 19), 4, 4);
      p.drawText(pos + 12, 24, k ? right : left);
      QPointF prev;
      for (int i = 0; i < v.size(); i++) {
        QPointF q(64 + i * w / (v.size() - 1), 38 + h * (1 - v[i] / top));
        if (i)
          p.drawLine(prev, q);
        p.drawEllipse(q, 3, 3);
        prev = q;
      }
    }
  }
};
struct Lab : QWidget {
  QComboBox kind;
  QSpinBox seed;
  Plot plot;
  QLabel result, description;
  void calculate() {
    int k = kind.currentIndex();
    mt19937 rng(seed.value());
    plot.x.clear();
    plot.a.clear();
    plot.b.clear();
    QStringList names = {"FCFS", "Round Robin", "First-Fit", "Best-Fit",
                         "SJF",  "Priority",    "killpg",    "kill loop"};
    plot.left = names[k * 2];
    plot.right = names[k * 2 + 1];
    QStringList axes = {
        "Queued messages   /   mean wait in ms   •   3 ms quantum",
        "Allocations   /   internal fragmentation in %   •   fixed partitions",
        "Queued transfers   /   mean wait in seconds   •   two workers",
        "Processes   /   median stop time in ms   •   saved Linux benchmark"};
    description.setText(axes[k]);
    seed.setEnabled(k < 3);
    if (k == 3) {
      QFile f("../graphs/pause.csv");
      f.open(QIODevice::ReadOnly);
      f.readLine();
      while (!f.atEnd()) {
        auto fields = f.readLine().trimmed().split(',');
        if (fields.size() == 3) {
          plot.x << fields[0].toDouble();
          plot.a << fields[1].toDouble();
          plot.b << fields[2].toDouble();
        }
      }
    } else
      for (int i = 1; i <= (k == 0 ? 20 : 10); i++) {
        int n = i * (k == 0 ? 10 : k == 1 ? 50 : 5);
        vector<int> jobs, pool;
        vector<Transfer> tx;
        for (int j = 0; j < n; j++) {
          jobs.push_back(k == 1 ? 16 + rng() % 497 : 1 + rng() % 12);
          pool.push_back(32 + rng() % 481);
          pool.push_back(512);
          tx.push_back({(1 + rng() % 100) / 10.0, int(rng() % 5)});
        }
        shuffle(pool.begin(), pool.end(), rng);
        plot.x << n;
        for (int b = 0; b < 2; b++)
          (b ? plot.b : plot.a) << (k == 0   ? delivery(jobs, b)
                                    : k == 1 ? waste(pool, jobs, b)
                                             : transferWait(tx, !b));
      }
    if (plot.x.isEmpty())
      result.setText("Missing CSV. Run make graphs from the project folder.");
    else
      result.setText(QString("At %1    |    %2   %3        %4   %5")
                         .arg(plot.x.last())
                         .arg(plot.left)
                         .arg(plot.a.last(), 0, 'f', 3)
                         .arg(plot.right)
                         .arg(plot.b.last(), 0, 'f', 3));
    plot.update();
  }
  Lab() {
    auto l = new QVBoxLayout(this);
    auto top = new QHBoxLayout;
    kind.addItems({"Room scheduling", "Message memory", "File scheduling",
                   "Group pause"});
    seed.setRange(1, 99999);
    seed.setValue(325);
    auto go = new QPushButton("Run comparison");
    auto save = secondary("Export CSV");
    top->addWidget(&kind, 1);
    top->addWidget(new QLabel("Seed"));
    top->addWidget(&seed);
    top->addWidget(go);
    top->addWidget(save);
    l->addLayout(top);
    l->addWidget(&description);
    l->addWidget(&plot, 1);
    result.setObjectName("metric");
    l->addWidget(&result);
    l->addWidget(new QLabel("One simulated workload per point. Group pause "
                            "reads the last benchmark from make graphs."));
    connect(go, &QPushButton::clicked, this, [this] { calculate(); });
    connect(&kind, &QComboBox::currentTextChanged, this,
            [this] { calculate(); });
    connect(save, &QPushButton::clicked, this, [this] {
      auto s = QFileDialog::getSaveFileName(this, "Save experiment",
                                            "comparison.csv");
      if (s.isEmpty())
        return;
      QSaveFile f(s);
      if (!f.open(QIODevice::WriteOnly)) {
        result.setText("Cannot write CSV");
        return;
      }
      QTextStream out(&f);
      out << "size," << plot.left << "," << plot.right << "\n";
      for (int i = 0; i < plot.x.size(); i++)
        out << plot.x[i] << "," << plot.a[i] << "," << plot.b[i] << "\n";
      out.flush();
      result.setText(f.commit() ? "CSV saved" : "Save failed");
    });
    calculate();
  }
};
// Follow only members of the actual module process group.
struct Inspector : QWidget {
  QTableWidget table;
  QLabel summary;
  QPlainTextEdit channels;
  Inspector() {
    auto l = new QVBoxLayout(this);
    l->addWidget(&summary);
    setupTable(table, {"Program", "PID", "Parent", "Group", "State", "Threads",
                       "RSS KiB", "FDs"});
    table.horizontalHeader()->setSectionResizeMode(
        0, QHeaderView::ResizeToContents);
    l->addWidget(&table, 1);
    l->addWidget(caption(
        "NAMED PIPES    /    Click a process to inspect its descriptors"));
    channels.setReadOnly(true);
    channels.setMaximumHeight(85);
    l->addWidget(&channels);
  }
  void sample(int group) {
    int selected = table.currentRow() >= 0
                       ? table.item(table.currentRow(), 1)->text().toInt()
                       : -1;
    int count = 0, threads = 0, mem = 0;
    QStringList descriptors;
    table.setRowCount(0);
    if (group <= 0) {
      summary.setText("Group offline");
      return;
    }
    for (auto pid :
         QDir("/proc").entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
      if (!pid.toInt() || getpgid(pid.toInt()) != group)
        continue;
      QString root = "/proc/" + pid + "/";
      QFile f(root + "status");
      if (!f.open(QIODevice::ReadOnly))
        continue;
      QMap<QString, QString> d;
      for (auto s : f.readAll().split('\n')) {
        int i = s.indexOf(':');
        if (i > 0)
          d[s.left(i)] = s.mid(i + 1).simplified();
      }
      auto fds =
          QDir(root + "fd").entryList(QDir::AllEntries | QDir::NoDotAndDotDot);
      if (pid.toInt() == selected)
        for (auto fd : fds) {
          auto path = (root + "fd/" + fd).toLocal8Bit();
          char buf[512];
          auto n = readlink(path.constData(), buf, sizeof(buf) - 1);
          if (n > 0) {
            buf[n] = 0;
            descriptors << fd + " → " + QString::fromLocal8Bit(buf);
          }
        }
      QStringList cells = {d["Name"],
                           pid,
                           d["PPid"],
                           QString::number(group),
                           d["State"].section(' ', 0, 0),
                           d["Threads"],
                           d["VmRSS"].section(' ', 0, 0),
                           QString::number(fds.size())};
      threads += cells[5].toInt();
      mem += cells[6].toInt();
      table.insertRow(count);
      for (int k = 0; k < cells.size(); k++)
        table.setItem(count, k, new QTableWidgetItem(cells[k]));
      if (pid.toInt() == selected)
        table.selectRow(count);
      count++;
    }
    summary.setText(
        QString("PGID %1     •     %2 processes     •     %3 threads     •     "
                "%4 MiB summed RSS     |     R running   S sleep   T stopped")
            .arg(group)
            .arg(count)
            .arg(threads)
            .arg(mem / 1024., 0, 'f', 1));
    if (descriptors.empty())
      for (auto s : QDir("/tmp").entryList(
               {"chat_srv_in", "chat_out_*", "file_req", "file_done"},
               QDir::System)) {
        struct stat st{};
        if (!lstat(("/tmp/" + s).toLocal8Bit(), &st) && S_ISFIFO(st.st_mode))
          descriptors << "/tmp/" + s;
      }
    auto next = descriptors.join("      ");
    if (channels.toPlainText() != next)
      channels.setPlainText(next);
  }
};
