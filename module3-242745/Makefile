CXX ?= g++
CXXFLAGS = -std=c++17 -Wall -Wextra -O2 -g -pthread -fPIC
QT ?= $(shell pkg-config --cflags --libs Qt5Widgets)
all: bin/chat_server bin/room_worker bin/chat_client bin/chat_logger bin/file_service bin/xfer_worker bin/desktop
bin:
	mkdir -p bin
bin/%: server/%.cpp common.hpp | bin
	$(CXX) $(CXXFLAGS) $< -o $@
bin/%: client/%.cpp common.hpp | bin
	$(CXX) $(CXXFLAGS) $< -o $@
bin/%: files/%.cpp common.hpp | bin
	$(CXX) $(CXXFLAGS) $< -o $@
bin/desktop: gui/main.cpp common.hpp | bin
	$(CXX) $(CXXFLAGS) $< -o $@ $(QT)
run: all
	./bin/desktop
test: all
	python3 tests/integration.py
	QT_QPA_PLATFORM=offscreen ./bin/desktop --smoke
	python3 tests/shutdown.py
bin/models: experiments/models.cpp server/experiment.hpp client/experiment.hpp files/experiment.hpp | bin
	$(CXX) $(CXXFLAGS) $< -o $@
graphs: bin/models
	python3 experiments/run.py
clean:
	rm -f bin/models bin/chat_server bin/room_worker bin/chat_client bin/chat_logger bin/file_service bin/xfer_worker bin/desktop
.PHONY: all clean run test graphs
