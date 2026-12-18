SRC := ../../lib/psxpsu/src
CXXFLAGS ?= -std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined
CXXFLAGS += -I$(SRC)

test_host: test_main.cpp $(wildcard $(SRC)/*.cpp) $(wildcard $(SRC)/*.h)
	$(CXX) $(CXXFLAGS) -o $@ test_main.cpp $(wildcard $(SRC)/*.cpp)

check: test_host
	./test_host

clean:
	rm -f test_host

.PHONY: check clean
.DEFAULT_GOAL := check
