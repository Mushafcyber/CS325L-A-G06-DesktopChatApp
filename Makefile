CXX ?= g++
CXXFLAGS = -std=c++17 -Wall -Wextra -O2 -g -pthread -fPIC
QT ?= $(shell pkg-config --cflags --libs Qt5Widgets)
all: bin/chat_server bin/room_worker bin/chat_client bin/chat_logger bin/file_service bin/xfer_worker bin/desktop
bin:
	mkdir -p bin
bin/%: module1-242730/%.cpp common.hpp extra-feature/process_group.hpp | bin
	$(CXX) $(CXXFLAGS) $< -o $@
bin/%: module2-242832/%.cpp common.hpp extra-feature/process_group.hpp | bin
	$(CXX) $(CXXFLAGS) $< -o $@
bin/%: module3-242745/%.cpp common.hpp extra-feature/process_group.hpp | bin
	$(CXX) $(CXXFLAGS) $< -o $@
bin/desktop: app/main.cpp common.hpp extra-feature/process_group.hpp app/actions.inc app/layout.inc extra-feature/pause_controls.inc app/lab.hpp module2-242832/experiment.hpp module1-242730/experiment.hpp module3-242745/experiment.hpp | bin
	$(CXX) $(CXXFLAGS) $< -o $@ $(QT)
run: all
	./bin/desktop
test: all
	python3 tests/integration.py
	QT_QPA_PLATFORM=offscreen ./bin/desktop --smoke
	python3 tests/shutdown.py
bin/models: experiments/models.cpp module1-242730/experiment.hpp module2-242832/experiment.hpp module3-242745/experiment.hpp | bin
	$(CXX) $(CXXFLAGS) $< -o $@
graphs: bin/models
	python3 experiments/run.py
clean:
	rm -f bin/models bin/chat_server bin/room_worker bin/chat_client bin/chat_logger bin/file_service bin/xfer_worker bin/desktop
.PHONY: all clean run test graphs
