CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Werror
SRC = test_main.cpp ../AntiTheftAlarm/MotionDetector.cpp ../AntiTheftAlarm/AlarmStateMachine.cpp

.PHONY: test clean
test: test_runner
	./test_runner

test_runner: $(SRC) ../AntiTheftAlarm/MotionDetector.h ../AntiTheftAlarm/AlarmStateMachine.h
	$(CXX) $(CXXFLAGS) -o $@ $(SRC) -lm

clean:
	rm -f test_runner
