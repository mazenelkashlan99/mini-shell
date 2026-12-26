# compiler settings
CXX      := g++
CXXFLAGS := -Wall -g

# build targets
TARGET := myshell
OBJECTS := command.o tokenizer.o

.PHONY: all clean

# build the shell by default
all: $(TARGET)

# link object files into the final executable
$(TARGET): $(OBJECTS)
	$(CXX) $(CXXFLAGS) -o $@ $^

# compile command.cc
command.o: command.cc command.h tokenizer.h
	$(CXX) $(CXXFLAGS) -c $< -o $@

# compile tokenizer.cc
tokenizer.o: tokenizer.cc tokenizer.h
	$(CXX) $(CXXFLAGS) -c $< -o $@

# remove generated object files and the executable
clean:
	rm -f $(OBJECTS) $(TARGET)
