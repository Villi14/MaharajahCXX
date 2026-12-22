// Trains the NNUE network (Nnue.h) on self-play data from `maharajah_texel gen`.
//
//   maharajah_nnue_train DATA[,DATA...] OUT.nnue [epochs] [threads] [lambda] [seed] [hidden] [decay] [mirror] [init] [rate]
//   maharajah_nnue_train check DATA[,DATA...] [threads] [hidden] [WEIGHTS.pt]
//     the direct gradient computation (FastStep) against libtorch's, and the time of both
//     DATA lines are "FEN;score;result" (score and result from white's point of view).
//     The target blends the search score and the result:
//     lambda * sigmoid(score / 400) + (1 - lambda) * result, fitted by AdamW on the
//     mean squared error of sigmoid(network output). 2 % of the positions are held
//     out for validation. The float network is quantized as Nnue.h reads it and
//     checked against the engine's evaluation of the held-out positions.
//     The rate drops tenfold over the last `decay` share of the epochs (default 0.3).
//     mirror 1: a training position without castling rights is mirrored a<->h with
//     probability 1/2 in each epoch (castling is the only file-asymmetric rule).
//     init: a float network (an earlier run's OUT.nnue.pt, same hidden) to start from instead of
//     random weights, to fine-tune a finished network on more data; "-" or none: random.
//     rate: the starting learning rate (default 1e-3; lower it when fine-tuning).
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
#include <array>
#include <atomic>
#include <barrier>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <numbers>
#include <numeric>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifndef _WIN32
#  include <fcntl.h>
#  include <unistd.h>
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

// The same input from the other side's point of view. Mirroring (feature ^ 7) commutes
// with it: the table changes the colour and the rank only.
constexpr auto other_feature = [] {
  std::array<std::int16_t, NnueArch::inputs> table{ };
  for(int piece{ }; piece < PieceCount::all; ++piece)
    for(int square{ }; square < 64; ++square)
      table[static_cast<std::size_t>(NnueArch::feature(white, piece, square))] = static_cast<std::int16_t>(NnueArch::feature(black, piece, square));
  return table;
}();
// it is its own inverse, so one table serves white and black to move
static_assert([] {
  for(std::size_t i{ }; i < other_feature.size(); ++i)
    if(static_cast<std::size_t>(other_feature[static_cast<std::size_t>(other_feature[i])]) != i || other_feature[i ^ 7] != (other_feature[i] ^ 7))
      return false;
  return true;
}());

// Positions with their input features: first[i][0, count[i]) are the active inputs of
// position i from the side to move's point of view; other_feature gives the other side's.
struct Dataset {
  // filled by append, moved to `blocks` by load's merge
  std::vector<std::int16_t> features;
  // the features of one merged part each: never copied again while the data grows
  std::vector<std::unique_ptr<std::int16_t[]>> blocks;
  std::vector<const std::int16_t*> first;
  std::vector<std::uint8_t> count;
  // no castling rights: the position mirrored a<->h has the same value
  std::vector<std::uint8_t> mirrorable;
  // side to move's point of view
  std::vector<float> score, result;
  std::vector<std::string> fens;

  [[nodiscard]] std::size_t size() const {
    return count.size();
  }
};

void append(Dataset& data, const BoardState& state, const float white_score, const float white_result, const std::string& fen, const bool keep_fen) {
  const Colors side = state.side;
  int count{ };
  for(int piece{ }; piece < PieceCount::all; ++piece) {
    for(u64 bitboard = state.bitboards[piece]; bitboard; bitboard &= bitboard - 1) {
      const int square = std::countr_zero(bitboard);
      data.features.push_back(static_cast<std::int16_t>(NnueArch::feature(side, piece, square)));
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
      auto block = std::make_unique_for_overwrite<std::int16_t[]>(part.features.size());
      std::copy(part.features.begin(), part.features.end(), block.get());
      const std::int16_t* first = block.get();
      for(const std::uint8_t count : part.count) {
        out.first.push_back(first);
        first += count;
      }
      out.blocks.push_back(std::move(block));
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
          append(held_out ? valid_parts[static_cast<std::size_t>(t)] : train_parts[static_cast<std::size_t>(t)],
                 board.state,
                 score,
                 result,
                 line.substr(0, first),
                 held_out);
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

// file flip of position `index` in this epoch: feature ^ 7 or ^ 0
int mirror_flip(const Dataset& data, const std::uint32_t index, const int mirror_epoch) {
  return mirror_epoch >= 0 && data.mirrorable[index] && ((index * 2654435761u + static_cast<std::uint32_t>(mirror_epoch) * 40503u) & 0x10000u) ? 7 : 0;
}

float target_of(const Dataset& data, const std::uint32_t index, const float lambda) {
  const float score_target = 1.0f / (1.0f + std::exp(-data.score[index] / static_cast<float>(eval_scale)));
  return lambda * score_target + (1.0f - lambda) * data.result[index];
}

// mirror_epoch >= 0: mirrorable positions are mirrored a<->h (feature ^ 7 flips the file)
// by a hash of the position and the epoch, so about half of them in each epoch
Batch make_batch(const Dataset& data,
                 const std::vector<std::uint32_t>& order,
                 const std::size_t begin,
                 const std::size_t end,
                 const float lambda,
                 const int mirror_epoch = -1) {
  std::vector<std::int64_t> stm, nstm, offsets;
  std::vector<float> target;
  stm.reserve((end - begin) * 34);
  nstm.reserve((end - begin) * 34);
  for(std::size_t i{ begin }; i < end; ++i) {
    const std::uint32_t index = order[i];
    offsets.push_back(static_cast<std::int64_t>(stm.size()));
    const int flip = mirror_flip(data, index, mirror_epoch);
    const std::int16_t* features = data.first[index];
    for(std::size_t j{ }; j < data.count[index]; ++j) {
      const int feature = features[j] ^ flip;
      stm.push_back(feature);
      nstm.push_back(other_feature[static_cast<std::size_t>(feature)]);
    }
    target.push_back(target_of(data, index, lambda));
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
      const torch::Tensor accumulator =
          F::embedding_bag(indices, feature_weights, F::EmbeddingBagFuncOptions().offsets(offsets).mode(torch::kSum)) + feature_bias;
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

// Runs a task on a fixed set of threads: task(t) for t in [0, size).
class ThreadPool {
  public:
  explicit ThreadPool(const int size)
      : size_(std::max(size, 1))
      , start_(size_)
      , finish_(size_) {
    for(int t{ 1 }; t < size_; ++t) {
      workers_.emplace_back([this, t] {
        for(;;) {
          start_.arrive_and_wait();
          if(!task_)
            return;
          (*task_)(t);
          finish_.arrive_and_wait();
        }
      });
    }
  }
  ThreadPool(const ThreadPool&) = delete;
  ThreadPool& operator=(const ThreadPool&) = delete;
  ~ThreadPool() {
    task_ = nullptr;
    start_.arrive_and_wait();
    for(std::thread& worker : workers_)
      worker.join();
  }
  void run(const std::function<void(int)>& task) {
    task_ = &task;
    start_.arrive_and_wait();
    task(0);
    finish_.arrive_and_wait();
  }
  [[nodiscard]] int size() const {
    return size_;
  }

  private:
  int size_;
  const std::function<void(int)>* task_{ };
  std::barrier<> start_, finish_;
  std::vector<std::thread> workers_;
};

// The inner loops, compiled for AVX2 + FMA as well (the release build targets plain x86-64)
#if defined(__x86_64__) && defined(__GNUC__) && !defined(__clang__)
#  define TRAIN_KERNEL __attribute__((target_clones("arch=haswell", "default"), noinline))
#else
#  define TRAIN_KERNEL
#endif

TRAIN_KERNEL void add_row(float* __restrict to, const float* __restrict from, const int n) {
  for(int i{ }; i < n; ++i)
    to[i] += from[i];
}

// sum of clamp(acc, 0, 1)^2 * weights
TRAIN_KERNEL float activated_dot(const float* __restrict acc, const float* __restrict weights, const int n) {
  constexpr int lanes{ 32 };
  float sums[lanes]{ };
  for(int i{ }; i < n; i += lanes) {
    for(int j{ }; j < lanes; ++j) {
      const float low = acc[i + j] > 0.0f ? acc[i + j] : 0.0f;
      const float value = low < 1.0f ? low : 1.0f;
      sums[j] += value * value * weights[i + j];
    }
  }
  float sum{ };
  for(const float value : sums)
    sum += value;
  return sum;
}

// output_gradient += slope * clamp(acc)^2; acc becomes the loss gradient of the accumulator
TRAIN_KERNEL void backward_row(float* __restrict acc, const float* __restrict weights, float* __restrict output_gradient, const float slope, const int n) {
  for(int i{ }; i < n; ++i) {
    const float x = acc[i];
    const float low = x > 0.0f ? x : 0.0f;
    const float value = low < 1.0f ? low : 1.0f;
    output_gradient[i] += slope * value * value;
    // like torch::clamp, the gradient passes at the bounds themselves
    const float inside = x <= 1.0f ? value : 0.0f;
    acc[i] = 2.0f * slope * weights[i] * inside;
  }
}

// Loss and gradients of NetworkImpl::forward with the mean squared error of the sigmoid,
// computed directly. libtorch's embedding_bag and its batch x hidden temporaries took
// most of a step. Positions are split over the threads, then the feature gradient is
// summed by columns, so no two threads write the same value and the result does not
// depend on timing.
class FastStep {
  public:
  FastStep(Network& network, const int threads)
      : network_(network)
      , pool_(threads)
      , hidden_(network->hidden)
      , accumulators_(new float[std::size_t{ 2 } * batch_size * static_cast<std::size_t>(hidden_)])
      , feature_gradient_(torch::zeros_like(network->feature_weights))
      , bias_gradient_(torch::zeros_like(network->feature_bias))
      , output_gradient_(torch::zeros_like(network->output_weights))
      , output_bias_gradient_(torch::zeros_like(network->output_bias))
      , parts_(static_cast<std::size_t>(pool_.size())) { }

  // summed squared error of order[begin, end); with `gradients` also sets the parameters'
  // gradients of the mean
  double run(const Dataset& data,
             const std::vector<std::uint32_t>& order,
             const std::size_t begin,
             const std::size_t end,
             const float lambda,
             const int mirror_epoch,
             const bool gradients) {
    const std::size_t n = end - begin, hidden = static_cast<std::size_t>(hidden_), threads = static_cast<std::size_t>(pool_.size());
    const float* weights = network_->feature_weights.data_ptr<float>();
    const float* bias = network_->feature_bias.data_ptr<float>();
    const float* output = network_->output_weights.data_ptr<float>();
    const float output_bias = network_->output_bias.data_ptr<float>()[0];

    pool_.run([&](const int t) {
      Part& part = parts_[static_cast<std::size_t>(t)];
      part.output_gradient.assign(2 * hidden, 0.0f);
      part.loss = part.slope = 0.0;
      for(std::size_t i = n * static_cast<std::size_t>(t) / threads; i < n * static_cast<std::size_t>(t + 1) / threads; ++i) {
        const std::uint32_t index = order[begin + i];
        const int flip = mirror_flip(data, index, mirror_epoch);
        float* acc = accumulators_.get() + i * 2 * hidden;
        std::copy_n(bias, hidden, acc);
        std::copy_n(bias, hidden, acc + hidden);
        const std::int16_t* features = data.first[index];
        for(std::size_t j{ }; j < data.count[index]; ++j) {
          const auto feature = static_cast<std::size_t>(features[j] ^ flip);
          add_row(acc, weights + feature * hidden, hidden_);
          add_row(acc + hidden, weights + static_cast<std::size_t>(other_feature[feature]) * hidden, hidden_);
        }
        const float value = activated_dot(acc, output, 2 * hidden_) + output_bias;
        const float sigmoid = 1.0f / (1.0f + std::exp(-value));
        const float error = sigmoid - target_of(data, index, lambda);
        part.loss += static_cast<double>(error) * error;
        if(gradients) {
          const float slope = 2.0f * error * sigmoid * (1.0f - sigmoid) / static_cast<float>(n);
          part.slope += slope;
          backward_row(acc, output, part.output_gradient.data(), slope, 2 * hidden_);
        }
      }
    });

    double loss{ }, slope{ };
    for(const Part& part : parts_) {
      loss += part.loss;
      slope += part.slope;
    }
    if(!gradients)
      return loss;

    float* feature_gradient = feature_gradient_.data_ptr<float>();
    float* bias_gradient = bias_gradient_.data_ptr<float>();
    float* output_gradient = output_gradient_.data_ptr<float>();
    pool_.run([&](const int t) {
      // whole cache lines of 16 floats a thread
      const std::size_t blocks = hidden / 16;
      const std::size_t from = blocks * static_cast<std::size_t>(t) / threads * 16, to = blocks * static_cast<std::size_t>(t + 1) / threads * 16;
      const int columns = static_cast<int>(to - from);
      if(columns == 0)
        return;
      for(std::size_t feature{ }; feature < NnueArch::inputs; ++feature)
        std::fill_n(feature_gradient + feature * hidden + from, columns, 0.0f);
      std::fill_n(bias_gradient + from, columns, 0.0f);
      for(std::size_t i{ }; i < n; ++i) {
        const std::uint32_t index = order[begin + i];
        const int flip = mirror_flip(data, index, mirror_epoch);
        const float* own = accumulators_.get() + i * 2 * hidden + from;
        const float* other = own + hidden;
        add_row(bias_gradient + from, own, columns);
        add_row(bias_gradient + from, other, columns);
        const std::int16_t* features = data.first[index];
        for(std::size_t j{ }; j < data.count[index]; ++j) {
          const auto feature = static_cast<std::size_t>(features[j] ^ flip);
          add_row(feature_gradient + feature * hidden + from, own, columns);
          add_row(feature_gradient + static_cast<std::size_t>(other_feature[feature]) * hidden + from, other, columns);
        }
      }
      for(std::size_t i = from; i < to; ++i) {
        output_gradient[i] = output_gradient[hidden + i] = 0.0f;
        for(const Part& part : parts_) {
          output_gradient[i] += part.output_gradient[i];
          output_gradient[hidden + i] += part.output_gradient[hidden + i];
        }
      }
    });
    output_bias_gradient_.data_ptr<float>()[0] = static_cast<float>(slope);
    network_->feature_weights.mutable_grad() = feature_gradient_;
    network_->feature_bias.mutable_grad() = bias_gradient_;
    network_->output_weights.mutable_grad() = output_gradient_;
    network_->output_bias.mutable_grad() = output_bias_gradient_;
    return loss;
  }

  private:
  struct Part {
    std::vector<float> output_gradient;
    double loss{ }, slope{ };
  };
  Network& network_;
  ThreadPool pool_;
  int hidden_;
  // batch x (side to move, other) x hidden
  std::unique_ptr<float[]> accumulators_;
  torch::Tensor feature_gradient_, bias_gradient_, output_gradient_, output_bias_gradient_;
  std::vector<Part> parts_;
};

// FastStep and libtorch's autograd, both in single precision, against libtorch in double
// precision: the largest gradient error relative to the largest gradient of that
// parameter, and the time of a step of each. Where an accumulator value lies within
// rounding of 1, single precision may put it on the other side of the clamp, where the
// gradient jumps (libtorch too); the hidden units with such a value are left out and counted.
int run_check(const std::string& data_paths, const int threads, const int hidden, const std::string& weights) {
  torch::set_num_threads(threads);
  torch::manual_seed(1);
  Dataset training, validation;
  load(data_paths, threads, training, validation);
  constexpr int steps{ 10 };
  if(training.size() < std::size_t{ steps } * batch_size) {
    std::cerr << "not enough positions\n";
    return 1;
  }
  Network network(hidden);
  if(!weights.empty())
    torch::load(network, weights);
  std::vector<std::uint32_t> order(training.size());
  std::iota(order.begin(), order.end(), 0u);
  std::shuffle(order.begin(), order.end(), std::mt19937(1));
  FastStep fast(network, threads);
  const std::vector<torch::Tensor> parameters = network->parameters();
  Network exact(hidden);
  exact->to(torch::kFloat64);
  const std::vector<torch::Tensor> exact_parameters = exact->parameters();
  {
    torch::NoGradGuard no_grad;
    for(std::size_t i{ }; i < parameters.size(); ++i)
      exact_parameters[i].copy_(parameters[i]);
  }
  using Clock = std::chrono::steady_clock;
  double torch_ms{ }, fast_ms{ }, worst_loss{ };
  std::int64_t left_out{ };
  std::vector<double> torch_error(parameters.size()), fast_error(parameters.size());
  for(int step{ }; step < steps; ++step) {
    const std::size_t begin = static_cast<std::size_t>(step) * batch_size;
    for(const torch::Tensor& parameter : parameters)
      parameter.mutable_grad() = torch::Tensor{ };
    auto start = Clock::now();
    const Batch batch = make_batch(training, order, begin, begin + batch_size, 0.75f, 1);
    const torch::Tensor loss = (torch::sigmoid(network->forward(batch)) - batch.target).square().mean();
    loss.backward();
    torch_ms += std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    for(const torch::Tensor& parameter : exact_parameters)
      parameter.mutable_grad() = torch::Tensor{ };
    const torch::Tensor exact_loss = (torch::sigmoid(exact->forward(batch)) - batch.target.to(torch::kFloat64)).square().mean();
    exact_loss.backward();
    torch::Tensor usable;
    {
      torch::NoGradGuard no_grad;
      const auto far_from_one = [&](const torch::Tensor& indices) {
        const torch::Tensor values =
            F::embedding_bag(indices, exact->feature_weights, F::EmbeddingBagFuncOptions().offsets(batch.side_to_move_offsets).mode(torch::kSum)) +
            exact->feature_bias;
        return (values - 1).abs().amin(0) > 1e-6;
      };
      usable = far_from_one(batch.side_to_move).logical_and(far_from_one(batch.other));
      left_out += hidden - usable.sum().item<std::int64_t>();
    }
    const auto error = [&](const std::size_t i) {
      const torch::Tensor expected = exact_parameters[i].grad();
      torch::Tensor difference = (parameters[i].grad() - expected).abs();
      // feature weights and biases: the last dimension is the hidden unit
      if(i < 2)
        difference = difference * usable;
      return (difference.max() / expected.abs().max()).item<double>();
    };
    for(std::size_t i{ }; i < parameters.size(); ++i)
      torch_error[i] = std::max(torch_error[i], error(i));
    start = Clock::now();
    const double fast_loss = fast.run(training, order, begin, begin + batch_size, 0.75f, 1, true) / batch_size;
    fast_ms += std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    worst_loss = std::max(worst_loss, std::abs(fast_loss / exact_loss.item<double>() - 1));
    for(std::size_t i{ }; i < parameters.size(); ++i)
      fast_error[i] = std::max(fast_error[i], error(i));
  }
  bool good = worst_loss < 1e-4;
  const char* const names[]{ "feature weights", "feature bias", "output weights", "output bias" };
  for(std::size_t i{ }; i < parameters.size(); ++i) {
    std::cerr << names[i] << ": gradient error libtorch " << torch_error[i] << ", direct " << fast_error[i] << '\n';
    good = good && fast_error[i] < 1e-4;
  }
  std::cerr << "loss error " << worst_loss << " (relative, " << steps << " steps of " << batch_size << "), " << left_out << " of " << steps * hidden
            << " hidden units left out\nlibtorch " << torch_ms / steps << " ms, direct " << fast_ms / steps << " ms a step\n"
            << (good ? "ok" : "FAILED") << '\n';
  return good ? 0 : 1;
}

double validation_loss(FastStep& fast, const Dataset& data, const float lambda) {
  std::vector<std::uint32_t> order(data.size());
  std::iota(order.begin(), order.end(), 0u);
  double sum{ };
  for(std::size_t begin{ }; begin < data.size(); begin += batch_size)
    sum += fast.run(data, order, begin, std::min(data.size(), begin + batch_size), lambda, -1, false);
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
  put_u32(out,
          static_cast<std::uint32_t>(static_cast<std::int32_t>(std::lround(network->output_bias.item<double>() * NnueArch::qa * NnueArch::qb) + bias_shift)));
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

// Each output weight rounded on its own goes up or down by chance, and the errors add up
// position by position (net8: 20 cp after the bias correction, net7 14). This picks the
// integer output weights and bias that bring the engine's evaluation closest, in least
// squares, to the float network on `positions` training positions, with the feature layer
// quantized as write_network writes it: coordinate descent from plain rounding, each step
// the best whole change of one weight. The error is reported on the held-out validation.
int run_requantize(
    const std::string& data_paths, const std::string& weights, const std::string& out_path, const int threads, const int hidden, const std::size_t positions) {
  torch::set_num_threads(threads);
  Dataset training, validation;
  load(data_paths, threads, training, validation);
  if(training.size() == 0 || validation.size() == 0) {
    std::cerr << "not enough positions\n";
    return 1;
  }
  Network network(hidden);
  try {
    torch::load(network, weights);
  } catch(const std::exception& error) {
    std::cerr << "cannot read " << weights << ": " << error.what() << '\n';
    return 1;
  }
  if(network->feature_weights.sizes() != torch::IntArrayRef{ NnueArch::inputs, hidden } ||
     network->output_weights.sizes() != torch::IntArrayRef{ 2 * hidden, 1 }) {
    std::cerr << weights << " is not a network with hidden " << hidden << '\n';
    return 1;
  }
  torch::NoGradGuard no_grad;
  write_network(network, out_path);
  print_quantization("plain rounding, held out", quantization_error(network, validation, out_path, 1));
  correct_quantization_shift(network, validation, out_path);

  std::vector<std::uint32_t> order(training.size());
  std::iota(order.begin(), order.end(), 0u);
  std::mt19937 rng(1);
  std::shuffle(order.begin(), order.end(), rng);
  order.resize(std::min(positions, order.size()));
  const auto n = static_cast<std::int64_t>(order.size());
  const int width = 2 * hidden;

  // clamp(acc, 0, qa)^2 of the engine, neuron by neuron (rows), and the float evaluation in cp
  const torch::Tensor q_weights = torch::round(network->feature_weights * NnueArch::qa).clamp(-32767, 32767);
  const torch::Tensor q_bias = torch::round(network->feature_bias * NnueArch::qa).clamp(-32767, 32767);
  torch::Tensor activated = torch::empty({ width, n });
  std::vector<double> residual(static_cast<std::size_t>(n));
  for(std::int64_t begin{ }; begin < n; begin += batch_size) {
    const std::int64_t end = std::min(n, begin + batch_size);
    const Batch batch = make_batch(training, order, static_cast<std::size_t>(begin), static_cast<std::size_t>(end), 1.0f);
    const auto bag = [&](const torch::Tensor& indices, const torch::Tensor& offsets) {
      const torch::Tensor accumulator = F::embedding_bag(indices, q_weights, F::EmbeddingBagFuncOptions().offsets(offsets).mode(torch::kSum)) + q_bias;
      return torch::clamp(accumulator, 0.0, NnueArch::qa).square();
    };
    activated.narrow(1, begin, end - begin)
        .copy_(torch::cat({ bag(batch.side_to_move, batch.side_to_move_offsets), bag(batch.other, batch.other_offsets) }, 1).t());
    const torch::Tensor expected = (network->forward(batch).squeeze(1) * eval_scale).to(torch::kFloat64).contiguous();
    std::copy_n(expected.data_ptr<double>(), end - begin, residual.begin() + begin);
  }
  activated = activated.contiguous();
  const float* a = activated.data_ptr<float>();

  // engine (before its integer truncations): (sum a * w / qa + bias) * scale / (qa * qb)
  const double bias_step = static_cast<double>(NnueArch::scale) / (NnueArch::qa * NnueArch::qb);
  const double weight_step = bias_step / NnueArch::qa;
  const torch::Tensor rounded = torch::round(network->output_weights.view(-1) * NnueArch::qb).clamp(-127, 127).to(torch::kInt32).contiguous();
  std::vector<int> w(rounded.data_ptr<int>(), rounded.data_ptr<int>() + width);
  int bias = static_cast<int>(std::lround(network->output_bias.item<double>() * NnueArch::qa * NnueArch::qb));
  std::vector<double> norm(static_cast<std::size_t>(width));
  for(int i{ }; i < width; ++i) {
    const float* row = a + static_cast<std::int64_t>(i) * n;
    double sum{ };
    for(std::int64_t k{ }; k < n; ++k) {
      residual[static_cast<std::size_t>(k)] -= weight_step * w[static_cast<std::size_t>(i)] * row[k];
      sum += static_cast<double>(row[k]) * row[k];
    }
    norm[static_cast<std::size_t>(i)] = sum;
  }
  for(double& r : residual)
    r -= bias_step * bias;
  const auto report = [&](const char* label) {
    double abs_sum{ }, square_sum{ };
    for(const double r : residual) {
      abs_sum += std::abs(r);
      square_sum += r * r;
    }
    std::fprintf(
        stderr, "%s: mean |diff| %.3f cp, rms %.3f cp on %lld sample positions\n", label, abs_sum / n, std::sqrt(square_sum / n), static_cast<long long>(n));
  };
  report("plain rounding, sample");
  const std::vector<int> start = w;
  for(int pass{ 1 }; pass <= 100; ++pass) {
    int changed{ };
    for(int i{ }; i < width; ++i) {
      if(norm[static_cast<std::size_t>(i)] == 0)
        continue;
      const float* row = a + static_cast<std::int64_t>(i) * n;
      double dot{ };
      for(std::int64_t k{ }; k < n; ++k)
        dot += residual[static_cast<std::size_t>(k)] * row[k];
      int& weight = w[static_cast<std::size_t>(i)];
      const int step = std::clamp(static_cast<int>(std::lround(dot / (weight_step * norm[static_cast<std::size_t>(i)]))), -127 - weight, 127 - weight);
      if(step == 0)
        continue;
      weight += step;
      ++changed;
      for(std::int64_t k{ }; k < n; ++k)
        residual[static_cast<std::size_t>(k)] -= weight_step * step * row[k];
    }
    const double mean = std::accumulate(residual.begin(), residual.end(), 0.0) / static_cast<double>(n);
    const int bias_change = static_cast<int>(std::lround(mean / bias_step));
    bias += bias_change;
    for(double& r : residual)
      r -= bias_step * bias_change;
    char label[64];
    std::snprintf(label, sizeof label, "pass %d, %d weights changed", pass, changed);
    report(label);
    if(changed == 0 && bias_change == 0)
      break;
  }
  int moved{ }, farthest{ };
  for(int i{ }; i < width; ++i) {
    const int distance = std::abs(w[static_cast<std::size_t>(i)] - start[static_cast<std::size_t>(i)]);
    moved += distance != 0;
    farthest = std::max(farthest, distance);
  }
  std::cerr << moved << " of " << width << " output weights differ from plain rounding, by at most " << farthest << '\n';

  // written from a copy: the float network stays the reference of the error below
  const torch::Tensor float_weights = network->output_weights.clone(), float_bias = network->output_bias.clone();
  std::vector<float> chosen(w.begin(), w.end());
  network->output_weights.copy_(torch::tensor(chosen).view({ width, 1 }) / NnueArch::qb);
  network->output_bias.fill_(static_cast<double>(bias) / (NnueArch::qa * NnueArch::qb));
  write_network(network, out_path);
  network->output_weights.copy_(float_weights);
  network->output_bias.copy_(float_bias);
  print_quantization("requantized, held out", quantization_error(network, validation, out_path, 1));
  print_quantization("requantized, held out (other half)", quantization_error(network, validation, out_path, 0));
  std::cerr << "network written to " << out_path << '\n';
  return 0;
}

constexpr double default_rate{ 1e-3 };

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
  if(saved_settings.numel() != static_cast<std::int64_t>(settings.size()) || !torch::equal(saved_settings, torch::tensor(settings, torch::kFloat64)))
    return -1;
  archive.read("network", network_archive);
  archive.read("optimizer", optimizer_archive);
  network->load(network_archive);
  optimizer.load(optimizer_archive);
  archive.read("epoch", epoch);
  return static_cast<int>(epoch.item<std::int64_t>());
}

int run(const std::string& data_paths,
        const std::string& out_path,
        const int epochs,
        const int threads,
        const float lambda,
        const unsigned seed,
        const int hidden,
        const double decay,
        const bool mirror,
        const std::string& init,
        const double start_rate) {
  torch::set_num_threads(threads);
  torch::manual_seed(seed);

  Dataset training, validation;
  load(data_paths, threads, training, validation);
  if(training.size() < batch_size || validation.size() == 0) {
    std::cerr << "not enough positions\n";
    return 1;
  }

  Network network(hidden);
  if(!init.empty()) {
    try {
      torch::load(network, init);
    } catch(const std::exception& error) {
      std::cerr << "cannot read " << init << ": " << error.what() << '\n';
      return 1;
    }
    if(network->feature_weights.sizes() != torch::IntArrayRef{ NnueArch::inputs, hidden } ||
       network->output_weights.sizes() != torch::IntArrayRef{ 2 * hidden, 1 }) {
      std::cerr << init << " is not a network with hidden " << hidden << '\n';
      return 1;
    }
    std::cerr << "starting from " << init << '\n';
  }
  torch::optim::AdamW optimizer(network->parameters(), torch::optim::AdamWOptions(start_rate).weight_decay(0.0));

  FastStep fast(network, threads);
  std::mt19937 rng(seed);
  std::vector<std::uint32_t> order(training.size());
  std::iota(order.begin(), order.end(), 0u);

  const std::string checkpoint = out_path + ".ckpt";
  Settings settings{ static_cast<double>(epochs),
                     lambda,
                     static_cast<double>(seed),
                     static_cast<double>(hidden),
                     decay,
                     mirror ? 1.0 : 0.0,
                     static_cast<double>(training.size()),
                     static_cast<double>(validation.size()) };
  // only when used, so that checkpoints of plain runs stay valid
  if(!init.empty() || start_rate != default_rate) {
    settings.push_back(init.empty() ? 0.0 : static_cast<double>(std::filesystem::file_size(init)));
    settings.push_back(start_rate);
  }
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
              << validation_loss(fast, validation, lambda) << '\n';
  } else {
    std::cerr << "validation loss " << validation_loss(fast, validation, lambda) << " before training\n";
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
      sum += fast.run(training, order, begin, begin + batch_size, lambda, mirror ? epoch : -1, true);
      optimizer.step();
      network->clip();
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    std::fprintf(stderr,
                 "epoch %d  rate %.2e  train %.6f  validation %.6f  (%.0f s)\n",
                 epoch,
                 rate,
                 sum / static_cast<double>(training.size() / batch_size * batch_size),
                 validation_loss(fast, validation, lambda),
                 seconds);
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
  if(argc >= 3 && std::string(argv[1]) == "check")
    return run_check(argv[2], argc > 3 ? std::stoi(argv[3]) : 8, argc > 4 ? std::stoi(argv[4]) : 768, argc > 5 ? argv[5] : "");
  if(argc >= 5 && std::string(argv[1]) == "requantize")
    return run_requantize(
        argv[2], argv[3], argv[4], argc > 5 ? std::stoi(argv[5]) : 2, argc > 6 ? std::stoi(argv[6]) : 768, argc > 7 ? std::stoul(argv[7]) : 400000);
  if(argc < 3) {
    std::cerr << "usage: " << argv[0] << " DATA[,DATA...] OUT.nnue [epochs] [threads] [lambda] [seed] [hidden] [decay] [mirror] [init] [rate]\n"
              << "       " << argv[0] << " check DATA[,DATA...] [threads] [hidden] [WEIGHTS.pt]\n"
              << "       " << argv[0] << " requantize DATA[,DATA...] WEIGHTS.pt OUT.nnue [threads] [hidden] [positions]\n";
    return 2;
  }
  const int epochs = argc > 3 ? std::stoi(argv[3]) : 20;
  const int threads = argc > 4 ? std::stoi(argv[4]) : 8;
  const float lambda = argc > 5 ? std::stof(argv[5]) : 0.75f;
  const unsigned seed = argc > 6 ? static_cast<unsigned>(std::stoul(argv[6])) : 1u;
  const int hidden = argc > 7 ? std::stoi(argv[7]) : 256;
  const double decay = argc > 8 ? std::clamp(std::stod(argv[8]), 0.05, 1.0) : 0.3;
  const bool mirror = argc > 9 && std::stoi(argv[9]) != 0;
  const std::string init = argc > 10 && std::string(argv[10]) != "-" ? argv[10] : "";
  const double rate = argc > 11 ? std::stod(argv[11]) : default_rate;
  if(!(rate > 0 && rate <= 0.1)) {
    std::cerr << "rate must be in (0, 0.1]\n";
    return 2;
  }
  if(hidden <= 0 || hidden % 32 != 0 || hidden > NnueArch::max_hidden) {
    std::cerr << "hidden must be a multiple of 32 up to " << NnueArch::max_hidden << '\n';
    return 2;
  }
  return run(argv[1], argv[2], epochs, threads, lambda, seed, hidden, decay, mirror, init, rate);
}
