// Trains the NNUE network (Nnue.h) on self-play data from `maharajah_texel gen`.
//
//   maharajah_nnue_train DATA[,DATA...] OUT.nnue [epochs] [threads] [lambda] [seed] [hidden] [decay] [mirror]
//     DATA lines are "FEN;score;result" (score and result from white's point of view).
//     The target blends the search score and the result:
//     lambda * sigmoid(score / 400) + (1 - lambda) * result, fitted by AdamW on the
//     mean squared error of sigmoid(network output). 2 % of the positions are held
//     out for validation. The float network is quantized as Nnue.h reads it and
//     checked against the engine's evaluation of the held-out positions.
//     The rate drops tenfold over the last `decay` share of the epochs (default 0.3).
//     mirror 1: a training position without castling rights is mirrored a<->h with
//     probability 1/2 in each epoch (castling is the only file-asymmetric rule).
//     Writes OUT.nnue after every epoch and the float network to OUT.nnue.pt at the end.
//     Checkpoint: after every epoch OUT.nnue.ckpt holds the float network, AdamW's state
//     and the epoch. A run with an existing checkpoint continues after its epoch (the
//     arguments and the data must be the same) and trains exactly as an uninterrupted run;
//     the checkpoint is removed when the run ends.
//     Built only when CMake finds libtorch (CMAKE_PREFIX_PATH=~/libtorch).
#include "../headers/Board.h"
#include "../headers/Nnue.h"

#include <torch/torch.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <numbers>
#include <numeric>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <fcntl.h>
#include <unistd.h>
#endif

using namespace maharajah;
namespace F = torch::nn::functional;

namespace {

constexpr int batch_size{ 16384 };
// float weights stay where the int16 quantization can hold them; an output weight
// times qa must fit int16 (NnueSimd.h screlu_dot)
constexpr double feature_clip{ 1.98 };
constexpr double output_clip{ 127.0 / NnueArch::qb };
constexpr double eval_scale{ NnueArch::scale };

// Positions with their input features: for position i, features
// [first[i], first[i] + count[i]) of `side_to_move` and of `other` are the active
// inputs from the side to move's and the other side's point of view.
struct Dataset {
  std::vector<std::int16_t> side_to_move, other;
  std::vector<std::uint32_t> first;
  std::vector<std::uint8_t> count;
  // no castling rights: the position mirrored a<->h has the same value
  std::vector<std::uint8_t> mirrorable;
  // side to move's point of view
  std::vector<float> score, result;
  std::vector<std::string> fens;

  [[nodiscard]] std::size_t size() const {
    return first.size();
  }
};

void append(Dataset& data, const BoardState& state, const float white_score, const float white_result, const std::string& fen, const bool keep_fen) {
  const Colors side = state.side;
  data.first.push_back(static_cast<std::uint32_t>(data.side_to_move.size()));
  int count{ };
  for(int piece{ }; piece < PieceCount::all; ++piece) {
    for(u64 bitboard = state.bitboards[piece]; bitboard; bitboard &= bitboard - 1) {
      const int square = std::countr_zero(bitboard);
      data.side_to_move.push_back(static_cast<std::int16_t>(NnueArch::feature(side, piece, square)));
      data.other.push_back(static_cast<std::int16_t>(NnueArch::feature(opponent(side), piece, square)));
      ++count;
    }
  }
  data.count.push_back(static_cast<std::uint8_t>(count));
  data.mirrorable.push_back(state.castle == 0);
  data.score.push_back(side == white ? white_score : -white_score);
  data.result.push_back(side == white ? white_result : 1.0f - white_result);
  if(keep_fen)
    data.fens.push_back(fen);
}

// Reads every file of the comma-separated list; every 50th position goes to `validation`.
// The text is read and parsed in chunks, so only one chunk of lines is in memory at a time.
void load(const std::string& paths, const int threads, Dataset& training, Dataset& validation) {
  constexpr std::size_t chunk_lines{ 2'000'000 };
  std::vector<std::string> lines;
  std::size_t total{ };
  std::atomic<long> rejected{ };

  const auto merge = [](std::vector<Dataset>& parts, Dataset& out) {
    for(Dataset& part : parts) {
      const auto offset = static_cast<std::uint32_t>(out.side_to_move.size());
      for(const std::uint32_t first : part.first)
        out.first.push_back(first + offset);
      out.side_to_move.insert(out.side_to_move.end(), part.side_to_move.begin(), part.side_to_move.end());
      out.other.insert(out.other.end(), part.other.begin(), part.other.end());
      out.count.insert(out.count.end(), part.count.begin(), part.count.end());
      out.mirrorable.insert(out.mirrorable.end(), part.mirrorable.begin(), part.mirrorable.end());
      out.score.insert(out.score.end(), part.score.begin(), part.score.end());
      out.result.insert(out.result.end(), part.result.begin(), part.result.end());
      out.fens.insert(out.fens.end(), part.fens.begin(), part.fens.end());
      part = Dataset{ };
    }
  };

  // parses `lines` (global line numbers from `total`) and appends them in their order
  const auto parse = [&] {
    std::vector<Dataset> train_parts(static_cast<std::size_t>(threads)), valid_parts(static_cast<std::size_t>(threads));
    std::vector<std::thread> workers;
    for(int t{ }; t < threads; ++t) {
      workers.emplace_back([&, t] {
        Board board;
        for(std::size_t i = lines.size() * t / threads; i < lines.size() * (t + 1) / threads; ++i) {
          const std::string& line = lines[i];
          const std::size_t first = line.find(';'), last = line.rfind(';');
          if(first == std::string::npos || first == last) {
            ++rejected;
            continue;
          }
          if(!board.parse_fen(std::string_view(line).substr(0, first))) {
            ++rejected;
            continue;
          }
          const float score = std::stof(line.substr(first + 1, last - first - 1));
          const float result = std::stof(line.substr(last + 1));
          const bool held_out = (total + i) % 50 == 0;
          append(held_out ? valid_parts[static_cast<std::size_t>(t)] : train_parts[static_cast<std::size_t>(t)], board.state, score, result, line.substr(0, first), held_out);
        }
      });
    }
    for(std::thread& worker : workers)
      worker.join();
    merge(train_parts, training);
    merge(valid_parts, validation);
    total += lines.size();
    lines.clear();
  };

  std::stringstream list(paths);
  for(std::string path; std::getline(list, path, ',');) {
    std::ifstream in(path);
    if(!in)
      std::cerr << "cannot read " << path << '\n';
    for(std::string line; std::getline(in, line);) {
      if(line.empty())
        continue;
      lines.push_back(std::move(line));
      if(lines.size() == chunk_lines)
        parse();
    }
  }
  parse();
  std::cerr << total << " lines read\n";
  std::cerr << training.size() << " training, " << validation.size() << " validation positions, " << rejected << " lines rejected\n";
}

struct Batch {
  torch::Tensor side_to_move, side_to_move_offsets, other, other_offsets, target;
};

// mirror_epoch >= 0: mirrorable positions are mirrored a<->h (feature ^ 7 flips the file)
// by a hash of the position and the epoch, so about half of them in each epoch
Batch make_batch(const Dataset& data, const std::vector<std::uint32_t>& order, const std::size_t begin, const std::size_t end, const float lambda,
                 const int mirror_epoch = -1) {
  std::vector<std::int64_t> stm, nstm, offsets;
  std::vector<float> target;
  stm.reserve((end - begin) * 34);
  nstm.reserve((end - begin) * 34);
  for(std::size_t i{ begin }; i < end; ++i) {
    const std::uint32_t index = order[i];
    offsets.push_back(static_cast<std::int64_t>(stm.size()));
    const int flip = mirror_epoch >= 0 && data.mirrorable[index] && ((index * 2654435761u + static_cast<std::uint32_t>(mirror_epoch) * 40503u) & 0x10000u) ? 7 : 0;
    for(std::uint32_t j{ data.first[index] }; j < data.first[index] + data.count[index]; ++j) {
      stm.push_back(data.side_to_move[j] ^ flip);
      nstm.push_back(data.other[j] ^ flip);
    }
    const float score_target = 1.0f / (1.0f + std::exp(-data.score[index] / static_cast<float>(eval_scale)));
    target.push_back(lambda * score_target + (1.0f - lambda) * data.result[index]);
  }
  const auto tensor = [](const auto& values, const torch::Dtype type) {
    return torch::from_blob(const_cast<void*>(static_cast<const void*>(values.data())), { static_cast<std::int64_t>(values.size()) }, type).clone();
  };
  const torch::Tensor offset_tensor = tensor(offsets, torch::kInt64);
  return { tensor(stm, torch::kInt64), offset_tensor, tensor(nstm, torch::kInt64), offset_tensor, tensor(target, torch::kFloat32).unsqueeze(1) };
}

struct NetworkImpl : torch::nn::Module {
  explicit NetworkImpl(const int hidden)
      : hidden(hidden) {
    feature_weights = register_parameter("feature_weights", torch::randn({ NnueArch::inputs, hidden }) * 0.05);
    feature_bias = register_parameter("feature_bias", torch::zeros({ hidden }));
    output_weights = register_parameter("output_weights", (torch::rand({ 2 * hidden, 1 }) * 2 - 1) / std::sqrt(2.0 * hidden));
    output_bias = register_parameter("output_bias", torch::zeros({ 1 }));
  }

  // network output (eval / scale)
  torch::Tensor forward(const Batch& batch) {
    const auto bag = [&](const torch::Tensor& indices, const torch::Tensor& offsets) {
      const torch::Tensor accumulator = F::embedding_bag(indices, feature_weights, F::EmbeddingBagFuncOptions().offsets(offsets).mode(torch::kSum)) + feature_bias;
      return torch::clamp(accumulator, 0.0, 1.0).square();
    };
    const torch::Tensor activated = torch::cat({ bag(batch.side_to_move, batch.side_to_move_offsets), bag(batch.other, batch.other_offsets) }, 1);
    return activated.matmul(output_weights) + output_bias;
  }

  void clip() {
    torch::NoGradGuard no_grad;
    feature_weights.clamp_(-feature_clip, feature_clip);
    output_weights.clamp_(-output_clip, output_clip);
  }

  int hidden;
  torch::Tensor feature_weights, feature_bias, output_weights, output_bias;
};
TORCH_MODULE(Network);

double validation_loss(Network& network, const Dataset& data, const float lambda) {
  torch::NoGradGuard no_grad;
  std::vector<std::uint32_t> order(data.size());
  std::iota(order.begin(), order.end(), 0u);
  double sum{ };
  for(std::size_t begin{ }; begin < data.size(); begin += batch_size) {
    const std::size_t end = std::min(data.size(), begin + batch_size);
    const Batch batch = make_batch(data, order, begin, end, lambda);
    sum += (torch::sigmoid(network->forward(batch)) - batch.target).square().sum().item<double>();
  }
  return sum / static_cast<double>(data.size());
}

void put_u32(std::ofstream& out, const std::uint32_t value) {
  for(int shift{ }; shift < 32; shift += 8)
    out.put(static_cast<char>(value >> shift));
}

void put_i16(std::ofstream& out, const torch::Tensor& values, const double factor) {
  const torch::Tensor quantized = torch::round(values.contiguous().view(-1) * factor).clamp(-32767, 32767).to(torch::kInt32);
  const auto accessor = quantized.accessor<int, 1>();
  for(std::int64_t i{ }; i < accessor.size(0); ++i) {
    const auto bits = static_cast<std::uint16_t>(static_cast<std::int16_t>(accessor[i]));
    out.put(static_cast<char>(bits));
    out.put(static_cast<char>(bits >> 8));
  }
}

// bias_shift: added to the written output bias, in its units (1 / (qa * qb))
void write_network(Network& network, const std::string& path, const int bias_shift = 0) {
  torch::NoGradGuard no_grad;
  std::ofstream out(path, std::ios::binary);
  out.write("MHNN", 4);
  put_u32(out, NnueArch::version);
  put_u32(out, NnueArch::inputs);
  put_u32(out, static_cast<std::uint32_t>(network->hidden));
  put_i16(out, network->feature_weights, NnueArch::qa);
  put_i16(out, network->feature_bias, NnueArch::qa);
  put_i16(out, network->output_weights, NnueArch::qb);
  put_u32(out, static_cast<std::uint32_t>(static_cast<std::int32_t>(std::lround(network->output_bias.item<double>() * NnueArch::qa * NnueArch::qb) + bias_shift)));
}

struct QuantizationError {
  // of quantized minus float, centipawns
  double mean{ }, mean_abs{ }, max_abs{ };
  double mean_abs_eval{ };
  std::size_t positions{ };
};

// The quantized network in the engine against the float one on up to 20000 held-out
// positions spread evenly over all the data; `half` 0 and 1 are disjoint samples.
// No positions: the engine rejects the file.
QuantizationError quantization_error(Network& network, const Dataset& validation, const std::string& path, const std::size_t half) {
  Nnue nnue;
  if(!nnue.load_weights(path.c_str())) {
    std::cerr << "the engine rejects " << path << '\n';
    return { };
  }
  torch::NoGradGuard no_grad;
  const std::size_t step = std::max<std::size_t>(validation.size() / 40000, 1);
  std::vector<std::uint32_t> order;
  for(std::size_t i{ half * step }; i < validation.size() && order.size() < 20000; i += 2 * step)
    order.push_back(static_cast<std::uint32_t>(i));
  QuantizationError result;
  if(order.empty())
    return result;
  const torch::Tensor float_eval = network->forward(make_batch(validation, order, 0, order.size(), 1.0f)) * eval_scale;
  const auto accessor = float_eval.accessor<float, 2>();
  Board board;
  for(std::size_t i{ }; i < order.size(); ++i) {
    (void)board.parse_fen(validation.fens[order[i]]);
    const double expected = accessor[static_cast<std::int64_t>(i)][0];
    const double error = nnue.evaluate(board.state) - expected;
    result.mean += error;
    result.mean_abs += std::abs(error);
    result.max_abs = std::max(result.max_abs, std::abs(error));
    result.mean_abs_eval += std::abs(expected);
  }
  result.positions = order.size();
  const auto n = static_cast<double>(order.size());
  result.mean /= n;
  result.mean_abs /= n;
  result.mean_abs_eval /= n;
  return result;
}

void print_quantization(const char* label, const QuantizationError& error) {
  std::cerr << label << " on " << error.positions << " positions: mean |diff| " << error.mean_abs << " cp, mean diff " << error.mean << " cp, max "
            << error.max_abs << " cp (mean |eval| " << error.mean_abs_eval << " cp)\n";
}

// Rounding the output weights to 1 / qb shifts every evaluation the same way for the side
// to move (net6: +23 cp). Measures the mean shift on one half of the sample, takes it off
// the written output bias and reports the error on the other half.
void correct_quantization_shift(Network& network, const Dataset& validation, const std::string& path) {
  const QuantizationError fitted = quantization_error(network, validation, path, 0);
  if(fitted.positions == 0)
    return;
  print_quantization("quantized vs float", quantization_error(network, validation, path, 1));
  const int shift = static_cast<int>(std::lround(-fitted.mean / NnueArch::scale * NnueArch::qa * NnueArch::qb));
  write_network(network, path, shift);
  print_quantization("output bias corrected", quantization_error(network, validation, path, 1));
}

// The run's settings and training size: a checkpoint resumes only the same run.
using Settings = std::vector<double>;

void save_checkpoint(Network& network, torch::optim::AdamW& optimizer, const int epoch, const Settings& settings, const std::string& path) {
  torch::serialize::OutputArchive archive, network_archive, optimizer_archive;
  network->save(network_archive);
  optimizer.save(optimizer_archive);
  archive.write("network", network_archive);
  archive.write("optimizer", optimizer_archive);
  archive.write("epoch", torch::tensor(static_cast<std::int64_t>(epoch)));
  archive.write("settings", torch::tensor(settings, torch::kFloat64));
  // a power cut leaves the old checkpoint or the new one, never half a file
  const std::string temporary = path + ".tmp";
  archive.save_to(temporary);
#ifndef _WIN32
  if(const int fd = ::open(temporary.c_str(), O_RDONLY); fd >= 0) {
    ::fsync(fd);
    ::close(fd);
  }
#endif
  std::filesystem::rename(temporary, path);
}

// the epoch the checkpoint ends with, or -1 when it belongs to another run
int load_checkpoint(Network& network, torch::optim::AdamW& optimizer, const Settings& settings, const std::string& path) {
  torch::serialize::InputArchive archive, network_archive, optimizer_archive;
  archive.load_from(path);
  torch::Tensor saved_settings, epoch;
  archive.read("settings", saved_settings);
  if(saved_settings.numel() != static_cast<std::int64_t>(settings.size()) ||
     !torch::equal(saved_settings, torch::tensor(settings, torch::kFloat64)))
    return -1;
  archive.read("network", network_archive);
  archive.read("optimizer", optimizer_archive);
  network->load(network_archive);
  optimizer.load(optimizer_archive);
  archive.read("epoch", epoch);
  return static_cast<int>(epoch.item<std::int64_t>());
}

int run(const std::string& data_paths, const std::string& out_path, const int epochs, const int threads, const float lambda, const unsigned seed, const int hidden,
        const double decay, const bool mirror) {
  torch::set_num_threads(threads);
  torch::manual_seed(seed);

  Dataset training, validation;
  load(data_paths, threads, training, validation);
  if(training.size() < batch_size || validation.size() == 0) {
    std::cerr << "not enough positions\n";
    return 1;
  }

  Network network(hidden);
  constexpr double start_rate{ 1e-3 };
  torch::optim::AdamW optimizer(network->parameters(), torch::optim::AdamWOptions(start_rate).weight_decay(0.0));

  std::mt19937 rng(seed);
  std::vector<std::uint32_t> order(training.size());
  std::iota(order.begin(), order.end(), 0u);

  const std::string checkpoint = out_path + ".ckpt";
  const Settings settings{ static_cast<double>(epochs), lambda, static_cast<double>(seed), static_cast<double>(hidden), decay,
                           mirror ? 1.0 : 0.0, static_cast<double>(training.size()), static_cast<double>(validation.size()) };
  int done{ };
  if(std::filesystem::exists(checkpoint)) {
    done = load_checkpoint(network, optimizer, settings, checkpoint);
    if(done < 0) {
      std::cerr << checkpoint << " belongs to a run with other arguments or data; remove it to start anew\n";
      return 1;
    }
    // the order of each epoch follows from the previous one: replay the finished epochs' shuffles
    for(int epoch{ 1 }; epoch <= done; ++epoch)
      std::shuffle(order.begin(), order.end(), rng);
    std::cerr << "resuming after epoch " << done << " of " << epochs << " from " << checkpoint << ", validation loss "
              << validation_loss(network, validation, lambda) << '\n';
  } else {
    std::cerr << "validation loss " << validation_loss(network, validation, lambda) << " before training\n";
  }

  for(int epoch = done + 1; epoch <= epochs; ++epoch) {
    // the rate drops tenfold over the last `decay` share of the epochs, cosine-shaped
    const double progress = std::clamp((static_cast<double>(epoch - 1) / epochs - (1 - decay)) / decay, 0.0, 1.0);
    const double rate = start_rate * (0.1 + 0.9 * 0.5 * (1 + std::cos(std::numbers::pi * progress)));
    for(auto& group : optimizer.param_groups())
      static_cast<torch::optim::AdamWOptions&>(group.options()).lr(rate);

    std::shuffle(order.begin(), order.end(), rng);
    double sum{ };
    const auto start = std::chrono::steady_clock::now();
    for(std::size_t begin{ }; begin + batch_size <= training.size(); begin += batch_size) {
      const Batch batch = make_batch(training, order, begin, begin + batch_size, lambda, mirror ? epoch : -1);
      optimizer.zero_grad();
      const torch::Tensor loss = (torch::sigmoid(network->forward(batch)) - batch.target).square().mean();
      loss.backward();
      optimizer.step();
      network->clip();
      sum += loss.item<double>() * batch_size;
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::fprintf(stderr, "epoch %d  rate %.2e  train %.6f  validation %.6f  (%.0f s)\n", epoch, rate,
                 sum / static_cast<double>(training.size() / batch_size * batch_size), validation_loss(network, validation, lambda), seconds);
    write_network(network, out_path);
    save_checkpoint(network, optimizer, epoch, settings, checkpoint);
  }

  torch::save(network, out_path + ".pt");
  std::filesystem::remove(checkpoint);
  correct_quantization_shift(network, validation, out_path);
  std::cerr << "network written to " << out_path << '\n';
  return 0;
}

} // namespace

int main(const int argc, char** argv) {
  if(argc < 3) {
    std::cerr << "usage: " << argv[0] << " DATA[,DATA...] OUT.nnue [epochs] [threads] [lambda] [seed] [hidden] [decay] [mirror]\n";
    return 2;
  }
  const int epochs = argc > 3 ? std::stoi(argv[3]) : 20;
  const int threads = argc > 4 ? std::stoi(argv[4]) : 8;
  const float lambda = argc > 5 ? std::stof(argv[5]) : 0.75f;
  const unsigned seed = argc > 6 ? static_cast<unsigned>(std::stoul(argv[6])) : 1u;
  const int hidden = argc > 7 ? std::stoi(argv[7]) : 256;
  const double decay = argc > 8 ? std::clamp(std::stod(argv[8]), 0.05, 1.0) : 0.3;
  const bool mirror = argc > 9 && std::stoi(argv[9]) != 0;
  if(hidden <= 0 || hidden % 32 != 0 || hidden > NnueArch::max_hidden) {
    std::cerr << "hidden must be a multiple of 32 up to " << NnueArch::max_hidden << '\n';
    return 2;
  }
  return run(argv[1], argv[2], epochs, threads, lambda, seed, hidden, decay, mirror);
}
