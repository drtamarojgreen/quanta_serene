# QuantaSerene Makefile
# Builds the web server (QuantaSerene), the staff terminal application (QuantaSereneStaff),
# and the Specification-Driven Development (SDD) test suites.

CXX ?= g++
CXXFLAGS ?= -std=c++20 -Wall -Wno-deprecated -Isrc

ifeq ($(OS),Windows_NT)
    EXE = .exe
    PLATFORM_SRC = src/PlatformWindows.cpp
    PG_DIR ?= C:/Program Files/PostgreSQL/18
    PG_INC ?= -I"$(PG_DIR)/include"
    PQ_LIBS ?= "$(PG_DIR)/bin/libpq.dll"
    CRYPTO_LIBS ?= "$(PG_DIR)/bin/libcrypto-3-x64.dll"
    SSL_LIBS ?= "$(PG_DIR)/bin/libssl-3-x64.dll"
    CURL_LIBS ?= -lcurl
    ICAL_LIBS ?= -lical
    SYS_LIBS ?= -lws2_32
else
    EXE =
    PLATFORM_SRC = src/PlatformPosix.cpp
    PG_INC ?= $(shell pg_config --includedir 2>/dev/null | sed 's/^/-I/')
    PQ_LIBS ?= -lpq
    CRYPTO_LIBS ?= -lcrypto
    SSL_LIBS ?= -lssl
    CURL_LIBS ?= -lcurl
    ICAL_LIBS ?= -lical
    SYS_LIBS ?= -lpthread
    RM = rm -f
endif

# Shared core sources
COMMON_SRCS = \
	src/Config.cpp \
	src/Crypto.cpp \
	src/Database.cpp \
	src/Json.cpp \
	src/LocalPostgres.cpp \
	src/Prompt.cpp \
	src/Schedule.cpp \
	src/ScheduleDatabase.cpp \
	src/Text.cpp \
	src/TimeUtil.cpp \
	$(PLATFORM_SRC)

# Web server sources (architecturally isolated from StaffSchedule, AppointmentBook, and Notes)
SERVER_SRCS = \
	$(COMMON_SRCS) \
	src/Accounts.cpp \
	src/Activity.cpp \
	src/Availability.cpp \
	src/CalendarParser.cpp \
	src/CalendarSync.cpp \
	src/FeedFetcher.cpp \
	src/Mailer.cpp \
	src/WebServer.cpp \
	src/main.cpp

# Staff terminal application sources
STAFF_SRCS = \
	$(COMMON_SRCS) \
	src/Activity.cpp \
	src/AppointmentBook.cpp \
	src/Availability.cpp \
	src/CalendarParser.cpp \
	src/CalendarSync.cpp \
	src/CalendarView.cpp \
	src/Demo.cpp \
	src/Notes.cpp \
	src/NotesStore.cpp \
	src/OfficeHours.cpp \
	src/Sealing.cpp \
	src/StaffMenu.cpp \
	src/StaffSchedule.cpp \
	src/TerminalScreen.cpp \
	src/TextEditor.cpp \
	src/staff_main.cpp

SERVER_BIN = QuantaSerene$(EXE)
STAFF_BIN = QuantaSereneStaff$(EXE)

SDD_CORE_BIN = test_sdd_core$(EXE)
SDD_SCHED_BIN = test_sdd_scheduling$(EXE)
SDD_TUI_BIN = test_sdd_terminal_ui$(EXE)
SDD_SEC_BIN = test_sdd_security$(EXE)

all: $(SERVER_BIN) $(STAFF_BIN)

$(SERVER_BIN): $(SERVER_SRCS)
	$(CXX) $(CXXFLAGS) $(PG_INC) -o $@ $^ $(PQ_LIBS) $(CRYPTO_LIBS) $(SSL_LIBS) $(CURL_LIBS) $(ICAL_LIBS) $(SYS_LIBS)

$(STAFF_BIN): $(STAFF_SRCS)
	$(CXX) $(CXXFLAGS) $(PG_INC) -o $@ $^ $(PQ_LIBS) $(CRYPTO_LIBS) $(ICAL_LIBS) $(SYS_LIBS)

# Specification-Driven Development (SDD) Test Suites
$(SDD_CORE_BIN): tests/test_sdd_core.cpp tests/sdd_framework.h src/Text.cpp src/Json.cpp src/TimeUtil.cpp src/Config.cpp $(PLATFORM_SRC)
	$(CXX) $(CXXFLAGS) -o $@ tests/test_sdd_core.cpp src/Text.cpp src/Json.cpp src/TimeUtil.cpp src/Config.cpp $(PLATFORM_SRC)

$(SDD_SCHED_BIN): tests/test_sdd_scheduling.cpp tests/sdd_framework.h src/OfficeHours.cpp src/Availability.cpp src/AppointmentBook.cpp src/Schedule.cpp src/StaffSchedule.cpp src/CalendarView.cpp src/Crypto.cpp src/Database.cpp src/Text.cpp src/TimeUtil.cpp $(PLATFORM_SRC)
	$(CXX) $(CXXFLAGS) $(PG_INC) -o $@ tests/test_sdd_scheduling.cpp src/OfficeHours.cpp src/Availability.cpp src/AppointmentBook.cpp src/Schedule.cpp src/StaffSchedule.cpp src/CalendarView.cpp src/Crypto.cpp src/Database.cpp src/Text.cpp src/TimeUtil.cpp $(PLATFORM_SRC) $(PQ_LIBS) $(CRYPTO_LIBS)

$(SDD_TUI_BIN): tests/test_sdd_terminal_ui.cpp tests/sdd_framework.h src/TerminalScreen.cpp src/TerminalTheme.h src/CalendarView.cpp src/TextEditor.cpp src/Availability.cpp src/Schedule.cpp src/Crypto.cpp src/Database.cpp src/Text.cpp src/TimeUtil.cpp $(PLATFORM_SRC)
	$(CXX) $(CXXFLAGS) $(PG_INC) -o $@ tests/test_sdd_terminal_ui.cpp src/TerminalScreen.cpp src/CalendarView.cpp src/TextEditor.cpp src/Availability.cpp src/Schedule.cpp src/Crypto.cpp src/Database.cpp src/Text.cpp src/TimeUtil.cpp $(PLATFORM_SRC) $(PQ_LIBS) $(CRYPTO_LIBS)

$(SDD_SEC_BIN): tests/test_sdd_security.cpp tests/sdd_framework.h src/Accounts.cpp src/Crypto.cpp src/Sealing.cpp src/Database.cpp src/TimeUtil.cpp $(PLATFORM_SRC)
	$(CXX) $(CXXFLAGS) $(PG_INC) -o $@ tests/test_sdd_security.cpp src/Accounts.cpp src/Crypto.cpp src/Sealing.cpp src/Database.cpp src/TimeUtil.cpp $(PLATFORM_SRC) $(PQ_LIBS) $(CRYPTO_LIBS)

test: test-sdd

test-sdd: $(SDD_CORE_BIN) $(SDD_SCHED_BIN) $(SDD_TUI_BIN) $(SDD_SEC_BIN)
	./$(SDD_CORE_BIN)
	./$(SDD_SCHED_BIN)
	./$(SDD_TUI_BIN)
	./$(SDD_SEC_BIN)

clean:
ifeq ($(OS),Windows_NT)
	@cmd /C "for %%f in (src\*.o $(SERVER_BIN) $(STAFF_BIN) $(SDD_CORE_BIN) $(SDD_SCHED_BIN) $(SDD_TUI_BIN) $(SDD_SEC_BIN) test_runner test_json_runner test_script_runner test_bdd_runner) do @if exist %%f del /Q /F %%f"
else
	$(RM) src/*.o $(SERVER_BIN) $(STAFF_BIN) $(SDD_CORE_BIN) $(SDD_SCHED_BIN) $(SDD_TUI_BIN) $(SDD_SEC_BIN) test_runner test_json_runner test_script_runner test_bdd_runner
endif

.PHONY: all test test-sdd clean
