#include <boost/program_options.hpp>
#include <iostream>
#include <string>
#include <stdexcept>
#include <unordered_map>
#include <vector>
#include <functional>
#include <iomanip>
#include <limits>
#include "DEFLoader.hpp"
#include "LEFLoader.hpp"
#include "DataTransformer.hpp"
#include "GlobalRouter.hpp"

namespace po = boost::program_options;

enum class Algorithm { SA, SA_PAR, SA_SP, EDA, GA_FIXED, GA_CLASSIC };

Algorithm parseAlgorithm(const std::string& name) {
    static const std::unordered_map<std::string, Algorithm> map = {
        { "Simulated_Annealing", Algorithm::SA },
        { "Simulated_Annealing_Parallel", Algorithm::SA_PAR },
        { "Simulated_Annealing_Parallel_SP", Algorithm::SA_SP },
        { "EDA", Algorithm::EDA },
        { "GA_Fixed_Crossover", Algorithm::GA_FIXED },
        { "GA_Classic", Algorithm::GA_CLASSIC }
    };
    auto it = map.find(name);
    if (it == map.end()) throw std::runtime_error("Unknown algorithm: " + name);
    return it->second;
}

// Cartesian product of parameter vectors, without allocating all combinations.
template <typename T, typename F>
void forEach(const std::vector<T>& values, F&& action) {
    for (const auto& value : values) action(value);
}

int main(int argc, char* argv[]) {
    std::string lefFile, defFile;
    unsigned int cols = 0, rows = 0;
    std::vector<std::string> algorithmNames;
    std::vector<unsigned int> seeds;
    std::vector<size_t> iterations;
    std::vector<float> temperatures, alphas, epsilons, limits, mutationRates, crossoverRates;
    std::vector<unsigned int> threads, generations, populationSizes;

    po::options_description desc("Options (each parameter accepts one or more values)");
    desc.add_options()
        ("help,h", "show help")
        ("LEF", po::value<std::string>(&lefFile)->required(), "LEF path")
        ("DEF", po::value<std::string>(&defFile)->required(), "DEF path")
        ("cols", po::value<unsigned int>(&cols)->required(), "grid columns")
        ("rows", po::value<unsigned int>(&rows)->required(), "grid rows")
        ("algorithm", po::value<std::vector<std::string>>(&algorithmNames)->multitoken()->composing()->required(), "algorithms")
        ("seed", po::value<std::vector<unsigned int>>(&seeds)->multitoken()->composing()->required(), "seeds")
        ("iterations", po::value<std::vector<size_t>>(&iterations)->multitoken()->composing(), "SA iterations")
        ("temperature", po::value<std::vector<float>>(&temperatures)->multitoken()->composing(), "SA initial temperatures")
        ("alpha", po::value<std::vector<float>>(&alphas)->multitoken()->composing(), "SA cooling rate / EDA learning rate")
        ("eps", po::value<std::vector<float>>(&epsilons)->multitoken()->composing(), "SA epsilon")
        ("threads", po::value<std::vector<unsigned int>>(&threads)->multitoken()->composing(), "SA_PAR threads / SA_SP partitions")
        ("generations", po::value<std::vector<unsigned int>>(&generations)->multitoken()->composing(), "generations")
        ("populationSize", po::value<std::vector<unsigned int>>(&populationSizes)->multitoken()->composing(), "population sizes")
        ("limit", po::value<std::vector<float>>(&limits)->multitoken()->composing(), "EDA limits")
        ("mutationRate", po::value<std::vector<float>>(&mutationRates)->multitoken()->composing(), "GA mutation rates")
        ("crossoverRate", po::value<std::vector<float>>(&crossoverRates)->multitoken()->composing(), "GA classic crossover rates");

    po::variables_map vm;
    try {
        po::store(po::parse_command_line(argc, argv, desc), vm);
        if (vm.count("help")) { std::cout << desc << '\n'; return 0; }
        po::notify(vm);
        if (cols == 0 || rows == 0) throw std::runtime_error("Grid dimensions must be positive");
        for (const auto& name : algorithmNames) {
            const auto algo = parseAlgorithm(name);
            auto required = [&](const char* opt) {
                if (!vm.count(opt)) throw std::runtime_error(name + " requires --" + opt);
                };
            switch (algo) {
            case Algorithm::SA:
                required("iterations"); required("temperature"); required("alpha"); required("eps"); break;
            case Algorithm::SA_PAR:
            case Algorithm::SA_SP:
                required("iterations"); required("temperature"); required("alpha"); required("eps"); required("threads"); break;
            case Algorithm::EDA:
                required("generations"); required("populationSize"); required("alpha"); required("limit"); break;
            case Algorithm::GA_FIXED:
                required("generations"); required("populationSize"); required("mutationRate"); break;
            case Algorithm::GA_CLASSIC:
                required("generations"); required("populationSize"); required("mutationRate"); required("crossoverRate"); break;
            }
        }
    }
    catch (const std::exception& e) {
        std::cerr << "Argument error: " << e.what() << "\n" << desc << '\n';
        return 1;
    }

    try {
        std::cout << "Loading LEF and DEF once...\n";
        in::def::Loader defLoader;
        in::lef::Loader lefLoader;
        const auto design = defLoader.get(defFile);
        const auto library = lefLoader.get(lefFile);
        in::DataTransformer transformer(library, design);

        // A new router for EVERY run prevents one result from contaminating the next.
        // The LEF/DEF files and DataTransformer are reused.
        // Przygotowanie routera tylko raz
        std::cout << "Preparing GlobalRouter...\n";

        in::GlobalRouter router(transformer, cols, rows);
        router.createInitialSolution();

        // Licznik eksperymentów
        size_t runIndex = 0;

        // Uruchamianie kolejnych optymalizacji
        auto run = [&](const std::string& name,
            unsigned int seed,
            auto&& action)
            {
                std::cout << "\n=== BEGIN RUN " << ++runIndex
                    << " algorithm=" << name
                    << " seed=" << seed << " ===\n";

                // Wykorzystanie wcześniej przygotowanego routera
                action(router);

                std::cout << "=== END RUN " << runIndex
                    << " ===\n" << std::flush;
            };

        std::cout << std::setprecision(std::numeric_limits<float>::max_digits10);
        for (const auto& name : algorithmNames) {
            const auto algo = parseAlgorithm(name);
            switch (algo) {
            case Algorithm::SA:
            case Algorithm::SA_PAR:
            case Algorithm::SA_SP:
                forEach(iterations, [&](size_t it) {
                    forEach(temperatures, [&](float temp) {
                        forEach(alphas, [&](float alpha) {
                            forEach(epsilons, [&](float eps) {
                                auto withThreads = [&](unsigned int th) {
                                    forEach(seeds, [&](unsigned int seed) {
                                        std::cout << "PARAMS iterations=" << it << " temperature=" << temp
                                            << " alpha=" << alpha << " eps=" << eps
                                            << " threads=" << th << " seed=" << seed << '\n';
                                        run(name, seed, [&](in::GlobalRouter& router) {
                                            if (algo == Algorithm::SA) router.performSA(it, temp, alpha, eps, seed);
                                            else if (algo == Algorithm::SA_PAR) router.performSAPar(it, temp, alpha, eps, static_cast<int>(th), seed);
                                            else router.performSAParSpacePartitioned(it, temp, alpha, eps, th, seed);
                                            });
                                        });
                                    };
                                if (algo == Algorithm::SA) withThreads(0);
                                else forEach(threads, withThreads);
                                });
                            });
                        });
                    });
                break;
            case Algorithm::EDA:
                forEach(generations, [&](unsigned int gen) {
                    forEach(populationSizes, [&](unsigned int pop) {
                        forEach(alphas, [&](float alpha) {
                            forEach(limits, [&](float limit) {
                                forEach(seeds, [&](unsigned int seed) {
                                    std::cout << "PARAMS generations=" << gen << " populationSize=" << pop
                                        << " alpha=" << alpha << " limit=" << limit << " seed=" << seed << '\n';
                                    run(name, seed, [&](in::GlobalRouter& router) {
                                        router.performEDA(gen, pop, alpha, limit, seed);
                                        });
                                    });
                                });
                            });
                        });
                    });
                break;
            case Algorithm::GA_FIXED:
            case Algorithm::GA_CLASSIC:
                forEach(generations, [&](unsigned int gen) {
                    forEach(populationSizes, [&](unsigned int pop) {
                        forEach(mutationRates, [&](float mutation) {
                            auto withCrossover = [&](float crossover) {
                                forEach(seeds, [&](unsigned int seed) {
                                    std::cout << "PARAMS generations=" << gen << " populationSize=" << pop
                                        << " mutationRate=" << mutation << " crossoverRate=" << crossover
                                        << " seed=" << seed << '\n';
                                    run(name, seed, [&](in::GlobalRouter& router) {
                                        if (algo == Algorithm::GA_FIXED)
                                            router.performGeneticAlgorithm(gen, pop, mutation, seed);
                                        else
                                            router.performGeneticAlgorithmRandRatio(gen, pop, crossover, mutation, seed);
                                        });
                                    });
                                };
                            if (algo == Algorithm::GA_FIXED) withCrossover(0.0f); // not an API parameter
                            else forEach(crossoverRates, withCrossover);
                            });
                        });
                    });
                break;
            }
        }
        std::cout << "Finished " << runIndex << " runs.\n";
        return 0;
    }
    catch (const std::exception& e) {
        std::cerr << "Execution error: " << e.what() << '\n';
        return 2;
    }
}
