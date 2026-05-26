CXX      = g++
CXXFLAGS = -std=c++17 -Wall -Wextra $(shell pkg-config --cflags gtk+-3.0)
LDFLAGS  = $(shell pkg-config --libs gtk+-3.0)
TARGET   = usb_creator
SRC      = main.cpp

.PHONY: all clean install uninstall

all: $(TARGET)

$(TARGET): $(SRC)
	$(CXX) $(CXXFLAGS) -O2 -o $(TARGET) $(SRC) $(LDFLAGS)
	@echo "Build successful: ./$(TARGET)"

debug: $(SRC)
	$(CXX) $(CXXFLAGS) -g -o $(TARGET)_debug $(SRC) $(LDFLAGS)

install: all
	@bash install.sh

uninstall:
	@bash uninstall.sh

clean:
	rm -f $(TARGET) $(TARGET)_debug
