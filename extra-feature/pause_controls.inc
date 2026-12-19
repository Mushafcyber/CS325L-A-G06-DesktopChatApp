// Included in Window. The GUI remains outside the stopped group.
  void toggle() {
    if (service.pid < 1)
      return;
    if (signalModules(service.pid, paused)) {
      info("Process group unavailable");
      return;
    }
    paused = !paused;
    for (auto &[u, d] : desks)
      d.win->setEnabled(!paused);
    pauseButton.setText(paused ? "Resume All" : "Pause All");
    banner.setVisible(paused);
    info(paused ? "Paused • process group stopped"
                : "Resumed • process group continued");
    refresh();
  }
