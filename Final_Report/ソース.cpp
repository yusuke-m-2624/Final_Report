/****************************************************************************************
 * プログラム名：はり断面最適化プログラム
 *
 * 【概要】
 * 両端支持・中央集中荷重を受ける長方形断面のはりについて、
 * 許容たわみ・許容応力を満たす断面を探索し、その中で最も望ましい断面を提案する。
 * 解析結果はコンソールに表示するとともに、CSVファイルへ出力する。
 *
 * 備考:
 * - 単位は SI (m, N, Pa, kg, etc.)
 * - 中央集中荷重の最大たわみ: w_max = P L^3 / (48 E I)
 * - 最大曲げモーメント: M_max = P L / 4
 * - 曲げ応力: sigma_max = M_max * c / I, c = h/2
 *
 ****************************************************************************************/

#include <string>
#include <sstream>
#include <iostream>
#include <iomanip>
#include <stdexcept>
#include <memory>
#include <cmath>
#include <vector>
#include <fstream>
#include <limits>
#include <algorithm>

// Material クラス
class Material
{
private:
    std::string name_;
    double youngs_modulus_;    // [Pa]
    double density_;           // [kg/m^3]
    double yield_strength_;    // [Pa]
    double price_per_kg_;      // [currency/kg]

public:
    Material()
        : name_("Unknown"),
          youngs_modulus_(2.0e11),
          density_(7850.0),
          yield_strength_(2.5e8),
          price_per_kg_(1.0)
    {
    }

    Material(const std::string& name,
             double youngs_modulus,
             double density,
             double yield_strength,
             double price_per_kg)
        : name_(name),
          youngs_modulus_(youngs_modulus),
          density_(density),
          yield_strength_(yield_strength),
          price_per_kg_(price_per_kg)
    {
        Validate();
    }

    void Validate() const
    {
        if (name_.empty()) throw std::invalid_argument("Material: name empty");
        if (!(youngs_modulus_ > 0.0)) throw std::invalid_argument("Material: E must be > 0");
        if (!(density_ > 0.0)) throw std::invalid_argument("Material: density must be > 0");
        if (!(yield_strength_ >= 0.0)) throw std::invalid_argument("Material: yield_strength must be >= 0");
        if (!(price_per_kg_ >= 0.0)) throw std::invalid_argument("Material: price_per_kg must be >= 0");
    }

    const std::string& Name() const noexcept { return name_; }
    double YoungsModulus() const noexcept { return youngs_modulus_; }
    double Density() const noexcept { return density_; }
    double YieldStrength() const noexcept { return yield_strength_; }
    double PricePerKg() const noexcept { return price_per_kg_; }

    static std::string CsvHeader() { return "Name,E_pa,density_kg_per_m3,yield_strength_pa,price_per_kg"; }

    std::string ToCsvLine() const
    {
        std::ostringstream ss;
        ss << std::quoted(name_) << ','
           << std::setprecision(10) << youngs_modulus_ << ','
           << std::setprecision(10) << density_ << ','
           << std::setprecision(10) << yield_strength_ << ','
           << std::setprecision(10) << price_per_kg_;
        return ss.str();
    }
};

// Beam クラス
class Beam
{
private:
    double length_;                       // [m]
    double width_;                        // b [m]
    double height_;                       // h [m]
    double load_;                         // P [N]
    std::shared_ptr<Material> material_;

public:
    Beam()
        : length_(1.0), width_(0.1), height_(0.1), load_(100.0), material_(std::make_shared<Material>()) {}

    Beam(double length, double width, double height, double load, std::shared_ptr<Material> material)
        : length_(length), width_(width), height_(height), load_(load), material_(material)
    {
        Validate();
    }

    void Validate() const
    {
        if (!(length_ > 0.0)) throw std::invalid_argument("Beam: length must be > 0");
        if (!(width_ > 0.0)) throw std::invalid_argument("Beam: width must be > 0");
        if (!(height_ > 0.0)) throw std::invalid_argument("Beam: height must be > 0");
        if (!material_) throw std::invalid_argument("Beam: material is null");
    }

    double Length() const noexcept { return length_; }
    double Width() const noexcept { return width_; }
    double Height() const noexcept { return height_; }
    double Load() const noexcept { return load_; }
    std::shared_ptr<Material> MaterialPtr() const noexcept { return material_; }

    void SetLength(double L) { length_ = L; }
    void SetWidth(double b) { width_ = b; }
    void SetHeight(double h) { height_ = h; }
    void SetLoad(double P) { load_ = P; }
    void SetMaterial(std::shared_ptr<Material> m) { material_ = m; }

    // 断面積 [m^2]
    double Area() const noexcept { return width_ * height_; }

    // 断面二次モーメント I_x = b h^3 / 12 [m^4]
    double MomentOfInertia() const noexcept { return width_ * (height_ * height_ * height_) / 12.0; }

    // 体積 [m^3]
    double Volume() const noexcept { return Area() * length_; }

    // 質量 [kg]
    double Mass() const
    {
        return Volume() * material_->Density();
    }

    // コスト
    double Cost() const
    {
        return Mass() * material_->PricePerKg();
    }
};

// 解析結果
struct Result
{
    double deflection;   // 最大たわみ [m]
    double stress;       // 最大曲げ応力 [Pa]
    double mass;         // [kg]
    double cost;         // [currency]
    bool safe_deflection;
    bool safe_stress;
    double score;        // 総合評価スコア（小さいほど良い）

    // デフォルト初期化で安全に使える状態にする
    Result()
        : deflection(std::numeric_limits<double>::infinity()),
          stress(std::numeric_limits<double>::infinity()),
          mass(std::numeric_limits<double>::infinity()),
          cost(std::numeric_limits<double>::infinity()),
          safe_deflection(false),
          safe_stress(false),
          score(std::numeric_limits<double>::infinity())
    {
    }

    static std::string CsvHeader()
    {
        return "width_m,height_m,deflection_m,stress_pa,mass_kg,cost,score,combined_ok,deflection_ok,stress_ok";
    }

    std::string ToCsvLine(double width, double height) const
    {
        std::ostringstream ss;
        ss << std::setprecision(10)
           << width << ','
           << height << ','
           << deflection << ','
           << stress << ','
           << mass << ','
           << cost << ','
           << score << ','
           << (safe_deflection && safe_stress ? "TRUE" : "FALSE") << ','
           << (safe_deflection ? "TRUE" : "FALSE") << ','
           << (safe_stress ? "TRUE" : "FALSE");
        return ss.str();
    }
};

// BeamCalculator: 単一はりの解析
class BeamCalculator
{
public:
    // 中央集中荷重の解析（両端支持）
    // P: 荷重 [N], L: 長さ [m], E: ヤング率 [Pa], I: 断面二次モーメント [m^4], h: 高さ [m]
    static Result Analyze(const Beam& beam)
    {
        Result r;
        const double P = beam.Load();
        const double L = beam.Length();
        const double E = beam.MaterialPtr()->YoungsModulus();
        const double I = beam.MomentOfInertia();
        const double h = beam.Height();

        // 安全な計算のためゼロチェック
        if (I <= 0.0 || E <= 0.0) {
            r.deflection = std::numeric_limits<double>::infinity();
            r.stress = std::numeric_limits<double>::infinity();
        } else {
            // 最大たわみ w_max = P L^3 / (48 E I)
            r.deflection = P * L * L * L / (48.0 * E * I);

            // 最大曲げモーメント M = P L / 4
            const double M = P * L / 4.0;

            // 最大曲げ応力 sigma = M * c / I, c = h/2
            r.stress = M * (h / 2.0) / I;
        }

        r.mass = beam.Mass();
        r.cost = beam.Cost();

        // 安全フラグは外部（Optimizer）で許容値と比較して設定する
        r.safe_deflection = false;
        r.safe_stress = false;
        r.score = std::numeric_limits<double>::infinity();
        return r;
    }
};

// Optimizer: 探索と最適断面選定
class Optimizer
{
public:
    struct Candidate
    {
        Beam beam;
        Result result;

        // デフォルト初期化で未定義状態を回避
        Candidate()
            : beam(), result()
        {
        }

        Candidate(const Beam& b, const Result& r)
            : beam(b), result(r)
        {
        }
    };

    // 幅・高さを範囲指定で全探索し、条件を満たす断面の中から総合評価が最小のものを選ぶ
    // 評価: score = 0.5*(mass/max_mass) + 0.2*(cost/max_cost) + 0.3*(deflection/max_deflection)
    static std::pair<std::vector<Candidate>, bool> FindBestBeam(
        std::shared_ptr<Material> material,
        double length,
        double load,
        double width_min, double width_max, double width_step,
        double height_min, double height_max, double height_step,
        double allowable_deflection,
        double allowable_stress,
        Candidate& out_best)
    {
        std::vector<Candidate> all_ok;
        // まず全候補を調べ、安全条件を満たすものを収集
        for (double b = width_min; b <= width_max + 1e-12; b += width_step) {
            for (double h = height_min; h <= height_max + 1e-12; h += height_step) {
                try {
                    Beam beam(length, b, h, load, material);
                    Result res = BeamCalculator::Analyze(beam);
                    res.safe_deflection = (res.deflection <= allowable_deflection);
                    res.safe_stress     = (res.stress <= allowable_stress);
                    if (res.safe_deflection && res.safe_stress) {
                        all_ok.emplace_back(beam, res);
                    }
                } catch (...) {
                    // 無効な寸法はスキップ
                    continue;
                }
            }
        }

        if (all_ok.empty()) {
            return std::make_pair(all_ok, false);
        }

        // 正規化に使う最大値を算出
        double max_mass = 0.0;
        double max_cost = 0.0;
        double max_deflection = 0.0;
        for (const auto& c : all_ok) {
            max_mass = std::max(max_mass, c.result.mass);
            max_cost = std::max(max_cost, c.result.cost);
            max_deflection = std::max(max_deflection, c.result.deflection);
        }

        // 正規化後の評価で最小スコアの候補を選択
        double best_score = std::numeric_limits<double>::infinity();
        Candidate best_candidate; // 初期化された Candidate
        for (auto& c : all_ok) {
            double nm = (max_mass > 0.0) ? (c.result.mass / max_mass) : 0.0;
            double nc = (max_cost > 0.0) ? (c.result.cost / max_cost) : 0.0;
            double nd = (max_deflection > 0.0) ? (c.result.deflection / max_deflection) : 0.0;

            // 評価重み: 重量 0.5, 価格 0.2, たわみ 0.3
            double score = 0.5 * nm + 0.2 * nc + 0.3 * nd;
            c.result.score = score;

            if (score < best_score) {
                best_score = score;
                best_candidate = c;
            }
        }

        out_best = best_candidate;
        return std::make_pair(all_ok, true);
    }
};

// CSVWriter
class CSVWriter
{
public:
    static bool SaveResults(const std::string& filename_all,
                            const std::vector<Optimizer::Candidate>& candidates,
                            const Optimizer::Candidate* best)
    {
        std::ofstream ofs(filename_all);
        if (!ofs) return false;

        ofs << Result::CsvHeader() << '\n';
        for (const auto& c : candidates) {
            ofs << c.result.ToCsvLine(c.beam.Width(), c.beam.Height()) << '\n';
        }
        if (best) {
            ofs << "\n# Best candidate\n";
            ofs << Result::CsvHeader() << '\n';
            ofs << best->result.ToCsvLine(best->beam.Width(), best->beam.Height()) << '\n';
        }
        return true;
    }
};

// ユーティリティ：ユーザー入力補助（簡易）
namespace util {
    template<typename T>
    T ReadOrDefault(const std::string& prompt, T defaultValue)
    {
        std::cout << prompt << " [" << defaultValue << "]: ";
        std::string line;
        if (!std::getline(std::cin, line)) return defaultValue;
        if (line.empty()) return defaultValue;
        std::istringstream ss(line);
        T v;
        if (ss >> v) return v;
        return defaultValue;
    }
}

int main()
{
    try {
        // サンプル材料ライブラリを拡充
        auto steel = std::make_shared<Material>("Steel", 2.0e11, 7850.0, 2.5e8, 1.0);
        auto aluminum = std::make_shared<Material>("Aluminum", 6.9e10, 2700.0, 2.7e8, 2.0);
        auto copper = std::make_shared<Material>("Copper", 1.1e11, 8960.0, 7.0e7, 6.0);
        auto titanium = std::make_shared<Material>("Titanium", 1.16e11, 4500.0, 8.8e8, 30.0);
        auto nylon = std::make_shared<Material>("Nylon", 2.5e9, 1150.0, 5.0e7, 3.0);
        auto carbon = std::make_shared<Material>("CarbonFiber", 7.0e10, 1600.0, 1.0e9, 20.0);

        std::cout << "材料選択: 1) Steel 2) Aluminum 3) Copper 4) Titanium 5) Nylon 6) CarbonFiber (default 1)\n";
        int choice = util::ReadOrDefault<int>("選択", 1);
        std::shared_ptr<Material> material;
        switch (choice) {
            case 2: material = aluminum; break;
            case 3: material = copper; break;
            case 4: material = titanium; break;
            case 5: material = nylon; break;
            case 6: material = carbon; break;
            default: material = steel; break;
        }

        double length = util::ReadOrDefault<double>("はり長さ L (m)", 1.0);
        double load   = util::ReadOrDefault<double>("中央集中荷重 P (N)", 1000.0);
        double allowable_deflection = util::ReadOrDefault<double>("許容たわみ (m)", 0.01);
        double allowable_stress     = util::ReadOrDefault<double>("許容応力 (Pa)", material->YieldStrength());

        std::cout << "\n探索条件（幅 b, 高さ h）\n";
        double bmin = util::ReadOrDefault<double>("幅最小 b_min (m)", 0.01);
        double bmax = util::ReadOrDefault<double>("幅最大 b_max (m)", 0.5);
        double bstep = util::ReadOrDefault<double>("幅刻み b_step (m)", 0.01);
        double hmin = util::ReadOrDefault<double>("高さ最小 h_min (m)", 0.01);
        double hmax = util::ReadOrDefault<double>("高さ最大 h_max (m)", 0.5);
        double hstep = util::ReadOrDefault<double>("高さ刻み h_step (m)", 0.01);

        std::cout << "\n解析を開始します...\n";

        Optimizer::Candidate best;
        auto pair_all = Optimizer::FindBestBeam(material, length, load,
                                                bmin, bmax, bstep,
                                                hmin, hmax, hstep,
                                                allowable_deflection, allowable_stress,
                                                best);
        std::vector<Optimizer::Candidate> candidates = pair_all.first;
        bool found = pair_all.second;

        std::cout << "探索完了: 条件を満たす候補数 = " << candidates.size() << "\n";

        if (found) {
            std::cout << std::fixed << std::setprecision(6);
            std::cout << "最適断面 (総合評価最小): b = " << best.beam.Width()
                      << " m, h = " << best.beam.Height() << " m\n";
            std::cout << "  評価スコア = " << best.result.score << "\n";
            std::cout << "  たわみ = " << best.result.deflection << " m\n";
            std::cout << "  応力 = " << best.result.stress << " Pa\n";
            std::cout << "  質量 = " << best.result.mass << " kg\n";
            std::cout << "  コスト = " << best.result.cost << "\n";
        } else {
            std::cout << "条件を満たす断面は見つかりませんでした。\n";
        }

        // CSV 出力
        const std::string out_filename = "beam_results.csv";
        bool ok = CSVWriter::SaveResults(out_filename, candidates, found ? &best : nullptr);
        if (ok) {
            std::cout << "結果を保存しました: " << out_filename << "\n";
        } else {
            std::cout << "CSV 保存に失敗しました。\n";
        }

    } catch (const std::exception& ex) {
        std::cerr << "例外が発生しました: " << ex.what() << "\n";
        return 1;
    }
    return 0;
}
