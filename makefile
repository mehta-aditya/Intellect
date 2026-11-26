CXX = g++
CXXFLAGS = -std=c++17 -Ofast -march=native
ODIR = bin
SDIR = src

ifeq ($(OS),Windows_NT)
EXEEXT = .exe
endif

HEADERS = $(wildcard $(SDIR)/*.hpp $(SDIR)/tools/*.hpp)
OFILES = board.o attacks.o engine.o eval.o move.o movegen.o sort.o uci.o misc.o width_search.o main.o
OBJECTS = $(addprefix $(ODIR)/,$(OFILES))
TARGET = intellect$(EXEEXT)
TESTING_TARGET = $(ODIR)/intellect_test$(EXEEXT)
TEST_OBJECTS = $(filter-out $(ODIR)/main.o $(ODIR)/uci.o,$(OBJECTS))

.PHONY: all test intellect_test clean
all: $(TARGET)

$(TARGET): $(OBJECTS)
	$(CXX) $(CXXFLAGS) $(OBJECTS) -o "$@"

$(TESTING_TARGET): $(TEST_OBJECTS) tests/regression.cpp
	$(CXX) $(CXXFLAGS) -I$(SDIR) tests/regression.cpp $(TEST_OBJECTS) -o "$@"

intellect_test: $(TESTING_TARGET)

test: $(TARGET) $(TESTING_TARGET)
	"$(TESTING_TARGET)"
	python tests/uci_regression.py "$(TARGET)"

$(OBJECTS): $(HEADERS)

$(ODIR)/%.o: $(SDIR)/%.cpp | $(ODIR)
	$(CXX) $(CXXFLAGS) -c "$<" -o "$@"

$(ODIR)/%.o: $(SDIR)/tools/%.cpp | $(ODIR)
	$(CXX) $(CXXFLAGS) -c "$<" -o "$@"

$(ODIR):
ifeq ($(OS),Windows_NT)
	mkdir "$(subst /,\,$@)"
else
	mkdir -p "$@"
endif
clean:
ifeq ($(OS),Windows_NT)
	if exist "$(subst /,\,$(ODIR))\*.o" del /Q "$(subst /,\,$(ODIR))\*.o"
else
	$(RM) "$(ODIR)"/*.o
endif
