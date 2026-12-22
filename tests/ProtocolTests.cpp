// Every UCI and xboard command, through Game::uci_loop (an "xboard" line switches it to
// xboard_loop). Search-heavy UCI cases (time controls, stop / isready while searching,
// mates) are in SearchTests.cpp.

#include "../headers/Game.h"
#include "../headers/Search.h"
#include "TestAccess.h"
#include "gtest/gtest.h"

#include <chrono>
#include <iostream>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

using namespace std;
using namespace maharajah;

namespace {

// Input as a GUI that waits for each answer gives it: a running search never sees the
// next line, because none is ever "available" (one character is handed out at a time).
class waiting_input : public streambuf {
  public:
  explicit waiting_input(string data)
      : data_(std::move(data)) { }

  protected:
  int_type underflow() override {
    if(position_ >= data_.size())
      return traits_type::eof();
    current_ = data_[position_++];
    setg(&current_, &current_, &current_ + 1);
    return traits_type::to_int_type(current_);
  }
  streamsize showmanyc() override {
    return 0;
  }

  private:
  string data_;
  size_t position_{ };
  char current_{ };
};

enum class Input {
  // lines are read only when the engine asks for them
  waits,
  // every line is there at once: a search reads the lines after "go" while it runs
  at_once
};

// Feeds `input` to the engine's command loop and returns everything it wrote.
string run(Game& game, const string& input, const Input mode = Input::waits) {
  waiting_input waiting{ input };
  istringstream at_once{ input };
  ostringstream out;
  auto* old_in = cin.rdbuf(mode == Input::waits ? static_cast<streambuf*>(&waiting) : at_once.rdbuf());
  auto* old_out = cout.rdbuf(out.rdbuf());

  game.uci_loop();

  cin.rdbuf(old_in);
  cout.rdbuf(old_out);
  return out.str();
}

vector<string> lines_of(const string& text) {
  vector<string> lines;
  istringstream in{ text };
  for(string line; getline(in, line);)
    lines.push_back(line);
  return lines;
}

bool has_line(const string& text, const string& line) {
  for(const string& each : lines_of(text)) {
    if(each == line)
      return true;
  }
  return false;
}

int count_prefix(const string& text, const string& prefix) {
  int count{ };
  for(const string& line : lines_of(text)) {
    if(line.starts_with(prefix))
      ++count;
  }
  return count;
}

// index of the first line starting with `prefix`, -1 if none
int line_index(const string& text, const string& prefix) {
  const vector<string> lines = lines_of(text);
  for(size_t index{ }; index < lines.size(); ++index) {
    if(lines[index].starts_with(prefix))
      return static_cast<int>(index);
  }
  return -1;
}

// xboard thinking lines: "ply score time nodes pv..."
vector<string> thinking_lines(const string& text) {
  static const regex thinking{ R"(^\d+ -?\d+ \d+ \d+( \S+)+$)" };
  vector<string> found;
  for(const string& line : lines_of(text)) {
    if(regex_match(line, thinking))
      found.push_back(line);
  }
  return found;
}

// the move of the engine's "move X" line, empty if none
string engine_move(const string& text) {
  for(const string& line : lines_of(text)) {
    if(line.starts_with("move "))
      return line.substr(5);
  }
  return { };
}

const string xboard_start{ "xboard\nprotover 2\n" };

} // namespace

class protocol_test : public testing::Test {
  public:
  Game game{ };
  Engine& engine() {
    return GameTestAccess::engine(game);
  }
  Board& board() {
    return GameTestAccess::board(game);
  }
  const auto& xboard() {
    return GameTestAccess::xboard(game);
  }
  string fen() {
    return board().to_fen();
  }
  string start_fen() {
    Board start;
    (void)start.parse_fen(Fen::start_position);
    return start.to_fen();
  }
};

// ---------------------------------------------------------------- UCI

TEST_F(protocol_test, uci_answers_id_options_and_uciok) {
  const string out = run(game, "uci\nquit\n");
  EXPECT_EQ(count_prefix(out, "id name Maharajah "), 1);
  EXPECT_EQ(count_prefix(out, "id author "), 1);
  for(const string option : { "Hash", "Skill Level", "Threads", "EvalFile", "UseNNUE", "Seed", "UCI_Chess960" })
    EXPECT_EQ(count_prefix(out, "option name " + option + " type "), 1) << option;
  EXPECT_TRUE(has_line(out, "uciok"));
  EXPECT_GT(line_index(out, "uciok"), line_index(out, "option name UCI_Chess960"));
}

TEST_F(protocol_test, uci_isready_answers_readyok) {
  EXPECT_TRUE(has_line(run(game, "isready\nquit\n"), "readyok"));
}

TEST_F(protocol_test, uci_ucinewgame_resets_the_position_and_the_hash) {
  const string out = run(game, "position startpos moves e2e4\ngo depth 5\nucinewgame\nquit\n");
  ASSERT_EQ(count_prefix(out, "bestmove "), 1);
  EXPECT_EQ(fen(), start_fen());
  EXPECT_EQ(engine().transposition_table.hashfull(), 0);
}

TEST_F(protocol_test, uci_position_startpos_fen_and_moves) {
  (void)run(game, "position startpos moves e2e4 e7e5 g1f3\nquit\n");
  EXPECT_EQ(board().ply, 3);
  EXPECT_EQ(board().state.side, black);

  (void)run(game, "position fen 4k3/8/8/8/8/8/8/M3K3 w - - 0 1 moves a1a8\nquit\n");
  EXPECT_EQ(board().state.piece_on(a8), M);
  EXPECT_EQ(board().state.side, black);
}

TEST_F(protocol_test, uci_go_depth_prints_info_lines_and_bestmove) {
  const string out = run(game, "position startpos\ngo depth 4\nquit\n");
  static const regex info{ R"(^info score (cp|mate) -?\d+ depth \d+ nodes \d+ nps \d+ hashfull \d+ time \d+ pv( \S+)+ ?$)" };
  int infos{ };
  for(const string& line : lines_of(out)) {
    if(line.starts_with("info ")) {
      EXPECT_TRUE(regex_match(line, info)) << line;
      ++infos;
    }
  }
  EXPECT_EQ(infos, 4);
  EXPECT_EQ(count_prefix(out, "bestmove "), 1);
  EXPECT_GT(line_index(out, "bestmove "), line_index(out, "info "));
}

TEST_F(protocol_test, uci_go_movetime_and_clock_play_a_move) {
  const string out = run(game, "position startpos\ngo movetime 50\ngo wtime 1000 btime 1000 winc 10 binc 10 movestogo 5\nquit\n");
  EXPECT_EQ(count_prefix(out, "bestmove "), 2);
}

TEST_F(protocol_test, uci_go_infinite_waits_for_stop) {
  const auto start = chrono::steady_clock::now();
  const string out = run(game, "position fen 8/8/8/4k3/8/8/4K3/8 w - - 0 1\ngo infinite\nisready\nstop\nquit\n");
  EXPECT_LT(chrono::steady_clock::now() - start, chrono::seconds(5));
  EXPECT_EQ(count_prefix(out, "bestmove "), 1);
  EXPECT_GT(line_index(out, "bestmove "), line_index(out, "readyok"));
}

TEST_F(protocol_test, uci_go_perft_counts_the_moves) {
  const string out = run(game, "position startpos\ngo perft 3\nquit\n");
  EXPECT_TRUE(has_line(out, "e2e4: 600"));
  EXPECT_TRUE(has_line(out, "Nodes searched: 8902"));
}

TEST_F(protocol_test, uci_stop_without_a_search_is_ignored) {
  const string out = run(game, "stop\nisready\nquit\n");
  EXPECT_EQ(count_prefix(out, "bestmove "), 0);
  EXPECT_TRUE(has_line(out, "readyok"));
}

TEST_F(protocol_test, uci_quit_ends_the_loop) {
  const string out = run(game, "quit\nisready\n");
  EXPECT_FALSE(has_line(out, "readyok"));
}

TEST_F(protocol_test, uci_end_of_input_ends_the_loop) {
  EXPECT_TRUE(has_line(run(game, "isready\n"), "readyok"));
}

TEST_F(protocol_test, uci_setoption_hash) {
  (void)run(game, "setoption name Hash value 16\nquit\n");
  EXPECT_EQ(engine().transposition_table.entries(), 16u * TranspositionTable::bytes_per_mb / 16);
  const size_t sixteen = engine().transposition_table.entries();
  (void)run(game, "setoption name Hash value 8\nquit\n");
  EXPECT_EQ(engine().transposition_table.entries() * 2, sixteen);
  // clamped to 4..1024 MB
  (void)run(game, "setoption name Hash value 1\nquit\n");
  EXPECT_EQ(engine().transposition_table.entries() * 4, sixteen);
}

TEST_F(protocol_test, uci_setoption_skill_level) {
  (void)run(game, "setoption name Skill Level value 3\nquit\n");
  EXPECT_EQ(engine().search_config.skill_level, 3);
}

TEST_F(protocol_test, uci_setoption_threads) {
  (void)run(game, "setoption name Threads value 4\nquit\n");
  EXPECT_EQ(engine().threads, 4);
  (void)run(game, "setoption name Threads value 1000\nquit\n");
  EXPECT_EQ(engine().threads, Engine::max_threads);
}

// Chess960: a Shredder-FEN position, castling as the king onto its rook ("g1h1": the
// king is already on g1, only the rook moves)
TEST_F(protocol_test, uci_chess960_position_and_castling) {
  (void)run(game,
            "setoption name UCI_Chess960 value true\n"
            "position fen 4k3/8/8/8/8/8/8/R5KR w HA - 0 1 moves g1h1\n"
            "quit\n");
  EXPECT_TRUE(Board::chess960_notation);
  EXPECT_EQ(fen(), "4k3/8/8/8/8/8/8/R4RK1 b - - 1 1");
  (void)run(game, "setoption name UCI_Chess960 value false\nquit\n");
  EXPECT_FALSE(Board::chess960_notation);
}

TEST_F(protocol_test, uci_setoption_evalfile) {
  const string out = run(game, "setoption name EvalFile value /nonexistent/net.nnue\nquit\n");
  EXPECT_TRUE(has_line(out, "info string cannot load the network /nonexistent/net.nnue"));
  (void)run(game, "setoption name EvalFile value <empty>\nquit\n");
  EXPECT_TRUE(engine().nnue.has_loaded_weights());
}

TEST_F(protocol_test, uci_setoption_usennue) {
  (void)run(game, "setoption name UseNNUE value false\nquit\n");
  EXPECT_EQ(engine().eval_config.eval_mode, EvalMode::classic);
  (void)run(game, "setoption name UseNNUE value true\nquit\n");
  EXPECT_EQ(engine().eval_config.eval_mode, EvalMode::nnue);
}

TEST_F(protocol_test, uci_setoption_seed) {
  (void)run(game, "setoption name Seed value 7\nquit\n");
  EXPECT_EQ(engine().random.state, 7u);
  // 0 keeps the seed the engine has
  (void)run(game, "setoption name Seed value 0\nquit\n");
  EXPECT_EQ(engine().random.state, 7u);
}

TEST_F(protocol_test, uci_unknown_option_and_command_are_ignored) {
  const string out = run(game, "setoption name Bogus value 1\nfoo bar\nisready\nquit\n");
  EXPECT_TRUE(has_line(out, "readyok"));
  EXPECT_EQ(lines_of(out).size(), 2u); // the banner and readyok
}

// ---------------------------------------------------------------- xboard

TEST_F(protocol_test, xboard_switches_from_uci_and_answers_protover_with_features) {
  const string out = run(game, xboard_start + "quit\n");
  EXPECT_TRUE(has_line(out, "feature done=0"));
  EXPECT_TRUE(has_line(out, "feature done=1"));
  EXPECT_GT(line_index(out, "feature done=1"), line_index(out, "feature myname="));
  const string features = lines_of(out)[line_index(out, "feature myname=")];
  for(const string feature : { "myname=\"Maharajah ",
                               " ping=1",
                               " setboard=1",
                               " usermove=1",
                               " time=1",
                               " sigint=0",
                               " sigterm=0",
                               " reuse=1",
                               " analyze=1",
                               " colors=0",
                               " san=0",
                               " memory=1",
                               " smp=1",
                               " variants=\"normal,maharajahd,fischerandom\"" })
    EXPECT_NE(features.find(feature), string::npos) << feature;
  for(const string option : { "Skill Level -spin", "UseNNUE -check", "EvalFile -file", "Seed -spin" })
    EXPECT_EQ(count_prefix(out, "feature option=\"" + option), 1) << option;
}

TEST_F(protocol_test, xboard_ping_answers_pong) {
  EXPECT_TRUE(has_line(run(game, xboard_start + "ping 42\nquit\n"), "pong 42"));
}

TEST_F(protocol_test, xboard_ignores_the_commands_it_needs_no_answer_for) {
  const string out = run(game,
                         xboard_start + "accepted setboard\nrejected san\nrandom\ncomputer\nname Someone\nrating 2000 1800\nics -\neasy\nhard\n"
                                        "draw\nhint\nbk\notim 1000\n.\n?\nping 1\nquit\n");
  EXPECT_EQ(out.find("Error"), string::npos) << out;
  EXPECT_TRUE(has_line(out, "pong 1"));
}

TEST_F(protocol_test, xboard_unknown_command_is_an_error) {
  EXPECT_TRUE(has_line(run(game, xboard_start + "frobnicate 3\nquit\n"), "Error (unknown command): frobnicate"));
}

TEST_F(protocol_test, xboard_new_resets_the_game) {
  (void)run(game, xboard_start + "force\nsd 3\nst 2\ntime 500\nusermove e2e4\nnew\nquit\n");
  EXPECT_EQ(fen(), start_fen());
  EXPECT_TRUE(xboard().moves.empty());
  EXPECT_FALSE(xboard().force);
  EXPECT_EQ(xboard().engine_side, black);
  EXPECT_EQ(xboard().depth, -1);
  EXPECT_EQ(xboard().clock_ms, -1);
}

TEST_F(protocol_test, xboard_variant_normal_maharajahd_and_fischerandom_only) {
  const string out = run(game, xboard_start + "variant normal\nvariant maharajahd\nvariant fischerandom\nvariant crazyhouse\nquit\n");
  EXPECT_EQ(count_prefix(out, "Error"), 1);
  EXPECT_TRUE(has_line(out, "Error (unsupported variant): crazyhouse"));
}

// Chess960 as a GUI sends it: the start by setboard (Shredder-FEN), castling as the king
// onto its rook or as O-O / O-O-O; the engine keeps the king-onto-rook form, so undo works
TEST_F(protocol_test, xboard_fischerandom_takes_castling_in_every_form) {
  const string start = "rk2r3/pppppppp/8/8/8/8/PPPPPPPP/RK2R3 w EAea - 0 1";
  const string out = run(game, xboard_start + "new\nvariant fischerandom\nforce\nsetboard " + start + "\nusermove O-O-O\nusermove b8a8\nquit\n");
  EXPECT_EQ(count_prefix(out, "Illegal move"), 0) << out;
  EXPECT_TRUE(xboard().fischerandom);
  EXPECT_TRUE(Board::chess960_notation);
  EXPECT_EQ(xboard().moves, (vector<string>{ "b1a1", "b8a8" }));
  EXPECT_EQ(fen(), "2krr3/pppppppp/8/8/8/8/PPPPPPPP/2KRR3 w - - 2 1");

  (void)run(game, xboard_start + "new\nvariant fischerandom\nforce\nsetboard " + start + "\nusermove b1e1\nundo\nO-O\nquit\n");
  EXPECT_EQ(xboard().moves, (vector<string>{ "b1e1" }));
  EXPECT_EQ(fen(), "rk2r3/pppppppp/8/8/8/8/PPPPPPPP/R4RK1 b ea - 1 1");

  // orthodox squares, any variant: e1g1, e1h1 and O-O are the same move
  for(const string castle : { "e1g1", "e1h1", "O-O", "0-0" }) {
    (void)run(game, xboard_start + "new\nforce\nsetboard r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1\nusermove " + castle + "\nquit\n");
    EXPECT_EQ(fen(), "r3k2r/8/8/8/8/8/8/R4RK1 b kq - 1 1") << castle;
  }

  (void)run(game, xboard_start + "new\nquit\n");
  EXPECT_FALSE(xboard().fischerandom);
  EXPECT_FALSE(Board::chess960_notation);
}

// The engine's own castling in fischerandom: king onto rook. O-O-O is the only mate here
// (the king stays on c1, the rook goes to d1; Ra1-d1 is blocked by the king).
TEST_F(protocol_test, xboard_fischerandom_engine_castles_king_onto_rook) {
  const string out = run(game, xboard_start + "new\nvariant fischerandom\nforce\nsetboard 2rkr3/2p1p3/8/8/8/8/8/R1K5 w A - 0 1\nsd 3\ngo\nquit\n");
  EXPECT_EQ(engine_move(out), "c1a1") << out;
}

// The Wall against the orthodox army as Akhara sends it: every Wall pawn may double-step
// and, as the list says, promote to M, C, A; Black plays orthodox chess.
TEST_F(protocol_test, xboard_maharajahd_plays_the_wall) {
  const string wall = "rnbqkbnr/dddddddd/8/8/DDDDDDDD/DDDDDDDD/DDDDDDDD/DNNDKNND w kq - 0 1 QRBNMCAqrbn";
  const string out =
      run(game,
          xboard_start + "new\nvariant maharajahd\nforce\nsetboard " + wall + "\nusermove a4a6\nusermove b7b5\nusermove h4h5\nusermove b5b3\nsd 2\ngo\nquit\n");
  EXPECT_EQ(count_prefix(out, "tellusererror"), 0) << out;
  EXPECT_TRUE(xboard().maharajahd);
  EXPECT_EQ(xboard().start_fen, wall);
  EXPECT_TRUE(board().state.compound_promotion[white]);
  EXPECT_FALSE(board().state.compound_promotion[black]);
  // b5b3 is refused: the pawn has moved
  EXPECT_TRUE(has_line(out, "Illegal move: b5b3"));
  EXPECT_EQ(xboard().moves.size(), 4u);
  EXPECT_FALSE(engine_move(out).empty());

  (void)run(game, xboard_start + "new\nquit\n");
  EXPECT_FALSE(xboard().maharajahd);
}

// Every mix of promotion list and D / d is played as written, none refused.
TEST_F(protocol_test, xboard_maharajahd_plays_every_mix_of_rules) {
  for(const string fen : { // double steps from anywhere, but orthodox promotion only
                           "rnbqkbnr/dddddddd/8/8/DDDDDDDD/DDDDDDDD/DDDDDDDD/DNNDKNND w kq - 0 1 QRBNqrbn",
                           // Black's p on its home rank has no double step
                           "rnbqkbnr/pppppppp/8/8/DDDDDDDD/DDDDDDDD/DDDDDDDD/DNNDKNND w kq - 0 1 QRBNMCAqrbn",
                           "rnbqkbnr/dddddddd/8/8/8/8/DDDDDDDD/RNBQKBNR w KQkq - 0 1 QRBNqrbn",
                           "4k3/2d5/8/3p4/8/2P5/8/M3K3 w - - 0 1 QRBNMCAqrbn" }) {
    Game other;
    const string out = run(other, xboard_start + "new\nvariant maharajahd\nforce\nsetboard " + fen + "\nquit\n");
    EXPECT_EQ(count_prefix(out, "tellusererror"), 0) << fen;
    EXPECT_EQ(GameTestAccess::board(other).to_fen(),
              fen == "rnbqkbnr/dddddddd/8/8/8/8/DDDDDDDD/RNBQKBNR w KQkq - 0 1 QRBNqrbn" ? string(Fen::start_position) : fen)
        << fen;
  }

  // a FEN without the list: D / d where written, the home rank elsewhere
  Game other;
  (void)run(other, xboard_start + "new\nvariant maharajahd\nforce\nsetboard rnbqkbnr/pppppppp/8/8/DDDDDDDD/8/8/4K3 w kq - 0 1\nquit\n");
  EXPECT_EQ(GameTestAccess::board(other).to_fen(), "rnbqkbnr/dddddddd/8/8/DDDDDDDD/8/8/4K3 w kq - 0 1 QRBNqrbn");
}

TEST_F(protocol_test, xboard_force_takes_moves_without_answering) {
  const string out = run(game, xboard_start + "new\nforce\nusermove e2e4\nusermove e7e5\nquit\n");
  EXPECT_EQ(engine_move(out), "");
  EXPECT_EQ(board().ply, 2);
  EXPECT_EQ(xboard().moves, (vector<string>{ "e2e4", "e7e5" }));
}

TEST_F(protocol_test, xboard_illegal_move_is_refused) {
  const string out = run(game, xboard_start + "new\nforce\nusermove e2e5\nusermove e1e2\nquit\n");
  EXPECT_TRUE(has_line(out, "Illegal move: e2e5"));
  EXPECT_TRUE(has_line(out, "Illegal move: e1e2"));
  EXPECT_EQ(board().ply, 0);
}

TEST_F(protocol_test, xboard_takes_a_move_without_usermove) {
  (void)run(game, xboard_start + "new\nforce\ne2e4\nquit\n");
  EXPECT_EQ(xboard().moves, vector<string>{ "e2e4" });
}

TEST_F(protocol_test, xboard_go_plays_the_side_to_move) {
  const string out = run(game, xboard_start + "new\nsd 2\ngo\nquit\n");
  const string move = engine_move(out);
  ASSERT_FALSE(move.empty());
  EXPECT_EQ(xboard().engine_side, white);
  EXPECT_EQ(xboard().moves, vector<string>{ move });
  EXPECT_EQ(board().state.side, black);
}

TEST_F(protocol_test, xboard_engine_answers_the_opponents_move) {
  // after "new" the engine plays black
  const string out = run(game, xboard_start + "new\nsd 2\nusermove e2e4\nquit\n");
  ASSERT_FALSE(engine_move(out).empty());
  EXPECT_EQ(xboard().moves.size(), 2u);
  EXPECT_EQ(board().state.side, white);
}

TEST_F(protocol_test, xboard_playother_plays_the_side_not_on_move) {
  const string out = run(game, xboard_start + "new\nforce\nsd 2\nplayother\nusermove e2e4\nquit\n");
  EXPECT_EQ(xboard().engine_side, black);
  EXPECT_FALSE(engine_move(out).empty());
  EXPECT_EQ(xboard().moves.size(), 2u);
}

TEST_F(protocol_test, xboard_level_st_sd_and_time) {
  (void)run(game, xboard_start + "level 40 5 0\nquit\n");
  EXPECT_EQ(xboard().moves_per_session, 40);
  EXPECT_EQ(xboard().base_ms, 300'000);
  EXPECT_EQ(xboard().increment_ms, 0);

  (void)run(game, xboard_start + "st 2\nlevel 0 2:30 1.5\nquit\n");
  EXPECT_EQ(xboard().moves_per_session, 0);
  EXPECT_EQ(xboard().base_ms, 150'000);
  EXPECT_EQ(xboard().increment_ms, 1500);
  // level replaces st
  EXPECT_EQ(xboard().movetime_ms, 0);

  (void)run(game, xboard_start + "level 0 0:30 0.1\nst 0.5\nsd 7\ntime 1234\nquit\n");
  EXPECT_EQ(xboard().base_ms, 30'000);
  EXPECT_EQ(xboard().increment_ms, 100);
  EXPECT_EQ(xboard().movetime_ms, 500);
  EXPECT_EQ(xboard().depth, 7);
  EXPECT_EQ(xboard().clock_ms, 12'340);
}

TEST_F(protocol_test, xboard_st_limits_the_time_per_move) {
  const auto start = chrono::steady_clock::now();
  const string out = run(game, xboard_start + "new\nst 0.1\ngo\nquit\n");
  EXPECT_LT(chrono::steady_clock::now() - start, chrono::seconds(2));
  EXPECT_FALSE(engine_move(out).empty());
}

TEST_F(protocol_test, xboard_time_limits_the_search_on_a_clock) {
  // one second left and 40 moves to go
  const auto start = chrono::steady_clock::now();
  const string out = run(game, xboard_start + "new\nlevel 40 1 0\ntime 100\notim 100\ngo\nquit\n");
  EXPECT_LT(chrono::steady_clock::now() - start, chrono::seconds(1));
  EXPECT_FALSE(engine_move(out).empty());
}

TEST_F(protocol_test, xboard_setboard_loads_a_position_with_compound_pieces) {
  (void)run(game, xboard_start + "new\nforce\nsetboard 4k3/8/8/8/8/8/8/M3K3 w - - 0 1\nusermove a1a8\nquit\n");
  EXPECT_EQ(board().state.piece_on(a8), M);
  EXPECT_EQ(xboard().start_fen, "4k3/8/8/8/8/8/8/M3K3 w - - 0 1");
  EXPECT_EQ(xboard().moves, vector<string>{ "a1a8" });
}

TEST_F(protocol_test, xboard_setboard_refuses_a_bad_position_and_keeps_the_game) {
  const string out = run(game, xboard_start + "new\nforce\nusermove e2e4\nsetboard nonsense\nsetboard 8/8/8/8/8/8/8/8 w - - 0 1\nquit\n");
  EXPECT_EQ(count_prefix(out, "tellusererror Illegal position"), 2);
  EXPECT_EQ(xboard().moves, vector<string>{ "e2e4" });
  EXPECT_EQ(board().ply, 1);
  EXPECT_EQ(board().state.piece_on(e4), P);
}

TEST_F(protocol_test, xboard_undo_and_remove_take_moves_back) {
  (void)run(game, xboard_start + "new\nforce\nusermove e2e4\nusermove e7e5\nusermove g1f3\nundo\nquit\n");
  EXPECT_EQ(xboard().moves, (vector<string>{ "e2e4", "e7e5" }));
  EXPECT_EQ(board().state.side, white);

  (void)run(game, xboard_start + "new\nforce\nusermove e2e4\nusermove e7e5\nusermove g1f3\nremove\nquit\n");
  EXPECT_EQ(xboard().moves, vector<string>{ "e2e4" });
  EXPECT_EQ(board().state.side, black);

  // more than there are: back to the start
  (void)run(game, xboard_start + "new\nforce\nusermove e2e4\nremove\nundo\nquit\n");
  EXPECT_EQ(fen(), start_fen());
}

TEST_F(protocol_test, xboard_undo_keeps_the_setboard_position) {
  (void)run(game, xboard_start + "new\nforce\nsetboard 4k3/8/8/8/8/8/8/M3K3 w - - 0 1\nusermove a1a8\nundo\nquit\n");
  EXPECT_EQ(board().state.piece_on(a1), M);
}

TEST_F(protocol_test, xboard_result_stops_the_engine_from_playing) {
  const string out = run(game, xboard_start + "new\nsd 2\nresult 1-0 {White resigns}\nusermove e2e4\nquit\n");
  EXPECT_TRUE(xboard().force);
  EXPECT_EQ(engine_move(out), "");
}

TEST_F(protocol_test, xboard_post_prints_thinking_and_nopost_does_not) {
  const string posted = run(game, xboard_start + "new\npost\nsd 3\ngo\nquit\n");
  EXPECT_EQ(thinking_lines(posted).size(), 3u) << posted;
  EXPECT_LT(line_index(posted, thinking_lines(posted).back()), line_index(posted, "move "));

  Game quiet;
  const string unposted = run(quiet, xboard_start + "new\nnopost\nsd 3\ngo\nquit\n");
  EXPECT_TRUE(thinking_lines(unposted).empty()) << unposted;
  EXPECT_FALSE(engine_move(unposted).empty());
}

TEST_F(protocol_test, xboard_thinking_reports_mate_as_100000_plus_moves) {
  const string out = run(game, xboard_start + "new\nforce\nsetboard 6k1/5ppp/8/8/8/8/8/R3K3 w - - 0 1\nsd 3\ngo\nquit\n");
  EXPECT_EQ(engine_move(out), "a1a8");
  const vector<string> thinking = thinking_lines(out);
  ASSERT_FALSE(thinking.empty());
  EXPECT_TRUE(thinking.back().starts_with("3 100001 ")) << thinking.back();
}

TEST_F(protocol_test, xboard_thinking_reports_being_mated_as_minus_100000_minus_moves) {
  // black to move is mated next move whatever it plays
  const string out = run(game, xboard_start + "new\nforce\nsetboard 7k/8/6K1/8/8/8/8/1R6 b - - 0 1\nsd 4\ngo\nquit\n");
  const vector<string> thinking = thinking_lines(out);
  ASSERT_FALSE(thinking.empty());
  EXPECT_TRUE(thinking.back().starts_with("4 -100001 ")) << thinking.back();
}

TEST_F(protocol_test, xboard_reports_the_result_when_there_is_no_move) {
  const string mated = run(game, xboard_start + "new\nforce\nsetboard k7/1Q6/1K6/8/8/8/8/8 b - - 0 1\ngo\nquit\n");
  EXPECT_TRUE(has_line(mated, "1-0 {White mates}"));
  EXPECT_EQ(engine_move(mated), "");

  Game white_mated;
  const string white_out = run(white_mated, xboard_start + "new\nforce\nsetboard K7/1q6/1k6/8/8/8/8/8 w - - 0 1\ngo\nquit\n");
  EXPECT_TRUE(has_line(white_out, "0-1 {Black mates}"));

  Game stalemate;
  const string stalemate_out = run(stalemate, xboard_start + "new\nforce\nsetboard k7/2Q5/1K6/8/8/8/8/8 b - - 0 1\ngo\nquit\n");
  EXPECT_TRUE(has_line(stalemate_out, "1/2-1/2 {Stalemate}"));
}

TEST_F(protocol_test, xboard_memory_and_cores) {
  (void)run(game, xboard_start + "memory 16\ncores 3\nquit\n");
  const size_t sixteen = engine().transposition_table.entries();
  EXPECT_EQ(engine().threads, 3);
  (void)run(game, xboard_start + "memory 8\nquit\n");
  EXPECT_EQ(engine().transposition_table.entries() * 2, sixteen);
}

TEST_F(protocol_test, xboard_option_sets_the_engine_options) {
  const string out = run(game, xboard_start + "option Skill Level=4\noption UseNNUE=0\noption Seed=9\noption Bogus=1\nquit\n");
  EXPECT_EQ(engine().search_config.skill_level, 4);
  EXPECT_EQ(engine().eval_config.eval_mode, EvalMode::classic);
  EXPECT_EQ(engine().random.state, 9u);
  EXPECT_TRUE(has_line(out, "Error (unknown option): Bogus"));

  const string evalfile = run(game, xboard_start + "option UseNNUE=1\noption EvalFile=/nonexistent/net.nnue\noption EvalFile=\nquit\n");
  EXPECT_EQ(engine().eval_config.eval_mode, EvalMode::nnue);
  EXPECT_TRUE(has_line(evalfile, "telluser cannot load the network /nonexistent/net.nnue"));
  EXPECT_TRUE(engine().nnue.has_loaded_weights());
}

TEST_F(protocol_test, xboard_analyze_thinks_without_moving_and_follows_the_game) {
  const string out = run(game, xboard_start + "new\nforce\nsd 2\nanalyze\nping 5\nusermove e2e4\nping 6\nexit\nping 7\nquit\n");
  EXPECT_EQ(engine_move(out), "");
  EXPECT_FALSE(xboard().analyzing);
  EXPECT_EQ(xboard().moves, vector<string>{ "e2e4" });
  // two analyses (before and after e2e4), two plies each
  EXPECT_EQ(thinking_lines(out).size(), 4u) << out;
  EXPECT_TRUE(has_line(out, "pong 5"));
  EXPECT_TRUE(has_line(out, "pong 6"));
  EXPECT_TRUE(has_line(out, "pong 7"));
}

TEST_F(protocol_test, xboard_analyze_answers_ping_while_searching) {
  // no depth limit: the analysis runs until "exit", and "ping" is answered meanwhile
  const auto start = chrono::steady_clock::now();
  const string out = run(game, xboard_start + "new\nforce\nanalyze\nping 8\nexit\nquit\n", Input::at_once);
  EXPECT_LT(chrono::steady_clock::now() - start, chrono::seconds(5));
  EXPECT_TRUE(has_line(out, "pong 8"));
  EXPECT_FALSE(xboard().analyzing);
}

TEST_F(protocol_test, xboard_move_now_plays_at_once_and_ping_waits_for_the_move) {
  // five minutes for 40 moves would think for seconds; "?" ends it
  const auto start = chrono::steady_clock::now();
  const string out = run(game, xboard_start + "new\nforce\ngo\n?\nping 9\nquit\n", Input::at_once);
  EXPECT_LT(chrono::steady_clock::now() - start, chrono::seconds(3));
  ASSERT_FALSE(engine_move(out).empty());
  EXPECT_GT(line_index(out, "pong 9"), line_index(out, "move "));
}

TEST_F(protocol_test, xboard_force_while_thinking_voids_the_move) {
  const string out = run(game, xboard_start + "new\nforce\ngo\nforce\nping 3\nquit\n", Input::at_once);
  EXPECT_EQ(engine_move(out), "");
  EXPECT_TRUE(has_line(out, "pong 3"));
  EXPECT_EQ(board().ply, 0);
  EXPECT_TRUE(xboard().moves.empty());
}

TEST_F(protocol_test, xboard_quit_while_thinking_ends_at_once) {
  const auto start = chrono::steady_clock::now();
  const string out = run(game, xboard_start + "new\nforce\ngo\nquit\nping 4\n", Input::at_once);
  EXPECT_LT(chrono::steady_clock::now() - start, chrono::seconds(3));
  EXPECT_EQ(engine_move(out), "");
  EXPECT_FALSE(has_line(out, "pong 4"));
}

// The end of the input during a search is seen on a real stdin only (uci_smoke.sh).
TEST_F(protocol_test, xboard_end_of_input_ends_the_loop) {
  const string out = run(game, xboard_start + "new\nsd 1\ngo\n");
  EXPECT_FALSE(engine_move(out).empty());
}

TEST_F(protocol_test, xboard_plays_a_game_as_akhara_drives_it) {
  // Akhara's referee: new, force, post, easy, ping; level; setboard; force, the moves
  // the engine has not seen, time, otim, go
  const string out = run(game,
                         xboard_start + "new\nforce\npost\neasy\nping 1\nlevel 0 0:02 0.1\n"
                                        "setboard rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBMKBNR w kq - 0 1\n"
                                        "force\nusermove e2e3\nusermove e7e5\ntime 200\notim 200\ngo\nping 2\nquit\n");
  EXPECT_TRUE(has_line(out, "pong 1"));
  // White holds the Maharajah, so it plays by the variant rules: without field 8 no pawn
  // of it may double-step
  EXPECT_EQ(out.find("Illegal move"), string::npos) << out;
  const string move = engine_move(out);
  ASSERT_FALSE(move.empty());
  EXPECT_FALSE(thinking_lines(out).empty());
  EXPECT_GT(line_index(out, "pong 2"), line_index(out, "move "));
  EXPECT_EQ(xboard().moves, (vector<string>{ "e2e3", "e7e5", move }));
}

TEST_F(protocol_test, uci_go_nodes_stops_at_the_limit) {
  const string out = run(game, "position startpos\ngo nodes 5000\nquit\n");
  EXPECT_NE(out.find("bestmove "), string::npos) << out;
  EXPECT_EQ(out.find("bestmove (none)"), string::npos) << out;
  EXPECT_EQ(GameTestAccess::engine(game).time_control.node_limit, 5000u);

  GameTestAccess::engine(game).time_control.poll_input = false;
  GameTestAccess::engine(game).transposition_table.clear();
  const SearchResult result = run_search(GameTestAccess::engine(game), Limits::max_ply);
  EXPECT_GE(result.nodes, 5000u);
  EXPECT_LE(result.nodes, 5100u);

  // too few for the first iteration: still a move
  const string tiny = run(game, "position startpos\ngo nodes 1\nquit\n");
  EXPECT_NE(tiny.find("bestmove "), string::npos) << tiny;
  EXPECT_EQ(tiny.find("bestmove (none)"), string::npos) << tiny;
}

TEST_F(protocol_test, uci_option_names_ignore_case) {
  (void)run(game, "setoption name skill level value 3\nsetoption name THREADS value 2\nquit\n");
  EXPECT_EQ(GameTestAccess::engine(game).search_config.skill_level, 3);
  EXPECT_EQ(GameTestAccess::engine(game).threads, 2);
}
