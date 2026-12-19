#include "Character.h"

#include <algorithm>
#include <cmath>
#include <functional>

using namespace DirectX;

namespace
{
    // ボーン番号（BuildSkeleton での追加順と一致させる）
    enum BoneId : int
    {
        Hips, Spine, Chest, Neck, Head,
        LeftShoulder, LeftUpperArm, LeftLowerArm, LeftHand,
        RightShoulder, RightUpperArm, RightLowerArm, RightHand,
        LeftUpperLeg, LeftLowerLeg, LeftFoot,
        RightUpperLeg, RightLowerLeg, RightFoot,
        BoneCount
    };

    // キャラクターは +Z 方向を向いて立つ。
    // 左手座標系なので、キャラクターの右手側が +X、左手側が -X になる。
    struct Side
    {
        float sign; // 左 = -1, 右 = +1（X 座標の符号）
        int   shoulder, upperArm, lowerArm, hand;
        int   upperLeg, lowerLeg, foot;
    };
    constexpr Side kSides[2] = {
        { -1.0f, LeftShoulder,  LeftUpperArm,  LeftLowerArm,  LeftHand,  LeftUpperLeg,  LeftLowerLeg,  LeftFoot  },
        { +1.0f, RightShoulder, RightUpperArm, RightLowerArm, RightHand, RightUpperLeg, RightLowerLeg, RightFoot },
    };

    float SmoothStep(float edge0, float edge1, float x)
    {
        const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    }

    float Lerp(float a, float b, float t)
    {
        return a + (b - a) * t;
    }

    // sRGB で指定した色を線形空間へ変換する（レンダーターゲットが sRGB なので頂点色は線形で持つ）。
    XMFLOAT3 SrgbColor(float r, float g, float b)
    {
        const auto toLinear = [](float c) { return std::pow(c, 2.2f); };
        return { toLinear(r), toLinear(g), toLinear(b) };
    }

    // ピッチ (X 軸)・ヨー (Y 軸)・ロール (Z 軸) [度] から回転クォータニオンを作る。
    // XMQuaternionRotationRollPitchYaw は「ロール → ピッチ → ヨー」の順に固定軸で回転する。
    XMFLOAT4 Euler(float pitchDeg, float yawDeg, float rollDeg)
    {
        XMFLOAT4 q;
        XMStoreFloat4(&q, XMQuaternionRotationRollPitchYaw(XMConvertToRadians(pitchDeg),
                                                           XMConvertToRadians(yawDeg),
                                                           XMConvertToRadians(rollDeg)));
        return q;
    }

    // =========================================================================
    // スケルトン
    //   バインドポーズでは全ボーンの回転が単位回転（向きがモデル空間の軸と一致）なので、
    //   アニメーションでは「X 軸回り = 前後に曲げる」「Z 軸回り = 左右に開く」と直感的に書ける。
    // =========================================================================
    void BuildSkeleton(Skeleton& skeleton)
    {
        const auto add = [&](BoneId id, const char* name, int parent, XMFLOAT3 offset, XMFLOAT3 tail)
        {
            if (skeleton.AddBone(name, parent, offset, tail) != id)
            {
                throw std::logic_error("ボーンの追加順序が BoneId と一致していません。");
            }
        };

        //   番号           名前              親              親からの位置 [m]           表示用の先端
        // 体幹（Y が上。腰の高さ 1.0m）
        add(Hips,          "Hips",          -1,            {  0.00f,  1.00f, 0.0f }, {  0.00f,  0.12f, 0.00f });
        add(Spine,         "Spine",         Hips,          {  0.00f,  0.12f, 0.0f }, {  0.00f,  0.22f, 0.00f });
        add(Chest,         "Chest",         Spine,         {  0.00f,  0.22f, 0.0f }, {  0.00f,  0.20f, 0.00f });
        add(Neck,          "Neck",          Chest,         {  0.00f,  0.20f, 0.0f }, {  0.00f,  0.10f, 0.00f });
        add(Head,          "Head",          Neck,          {  0.00f,  0.10f, 0.0f }, {  0.00f,  0.24f, 0.00f });
        // 腕（T ポーズ）
        add(LeftShoulder,  "LeftShoulder",  Chest,         { -0.04f,  0.14f, 0.0f }, { -0.15f,  0.00f, 0.00f });
        add(LeftUpperArm,  "LeftUpperArm",  LeftShoulder,  { -0.15f,  0.00f, 0.0f }, { -0.28f,  0.00f, 0.00f });
        add(LeftLowerArm,  "LeftLowerArm",  LeftUpperArm,  { -0.28f,  0.00f, 0.0f }, { -0.25f,  0.00f, 0.00f });
        add(LeftHand,      "LeftHand",      LeftLowerArm,  { -0.25f,  0.00f, 0.0f }, { -0.17f,  0.00f, 0.00f });
        add(RightShoulder, "RightShoulder", Chest,         {  0.04f,  0.14f, 0.0f }, {  0.15f,  0.00f, 0.00f });
        add(RightUpperArm, "RightUpperArm", RightShoulder, {  0.15f,  0.00f, 0.0f }, {  0.28f,  0.00f, 0.00f });
        add(RightLowerArm, "RightLowerArm", RightUpperArm, {  0.28f,  0.00f, 0.0f }, {  0.25f,  0.00f, 0.00f });
        add(RightHand,     "RightHand",     RightLowerArm, {  0.25f,  0.00f, 0.0f }, {  0.17f,  0.00f, 0.00f });
        // 脚（足首の高さ 0.10m）
        add(LeftUpperLeg,  "LeftUpperLeg",  Hips,          { -0.09f, -0.05f, 0.0f }, {  0.00f, -0.43f, 0.00f });
        add(LeftLowerLeg,  "LeftLowerLeg",  LeftUpperLeg,  {  0.00f, -0.43f, 0.0f }, {  0.00f, -0.42f, 0.00f });
        add(LeftFoot,      "LeftFoot",      LeftLowerLeg,  {  0.00f, -0.42f, 0.0f }, {  0.00f, -0.07f, 0.16f });
        add(RightUpperLeg, "RightUpperLeg", Hips,          {  0.09f, -0.05f, 0.0f }, {  0.00f, -0.43f, 0.00f });
        add(RightLowerLeg, "RightLowerLeg", RightUpperLeg, {  0.00f, -0.43f, 0.0f }, {  0.00f, -0.42f, 0.00f });
        add(RightFoot,     "RightFoot",     RightLowerLeg, {  0.00f, -0.42f, 0.0f }, {  0.00f, -0.07f, 0.16f });

        skeleton.Finalize();
    }

    // =========================================================================
    // メッシュ
    // =========================================================================

    // 回転体の断面半径の制御点
    struct ProfileKey
    {
        float t;       // 軸方向の位置
        float radiusU; // U 方向の半径
        float radiusV; // V 方向の半径
    };

    // 制御点 i と i+1 の間を 3 次エルミート補間する（接線は Catmull-Rom と同じく前後の点から求める）。
    float HermiteRadius(const std::vector<ProfileKey>& keys, size_t i, float u, float ProfileKey::*radius)
    {
        const auto tangent = [&](size_t j) -> float
        {
            // 両端の傾きは 0 にして、端のキャップと滑らかにつなぐ
            if (j == 0 || j + 1 >= keys.size())
            {
                return 0.0f;
            }
            return (keys[j + 1].*radius - keys[j - 1].*radius) / (keys[j + 1].t - keys[j - 1].t);
        };
        const float h   = keys[i + 1].t - keys[i].t;
        const float u2  = u * u;
        const float u3  = u2 * u;
        const float h00 = 2.0f * u3 - 3.0f * u2 + 1.0f;
        const float h10 = u3 - 2.0f * u2 + u;
        const float h01 = -2.0f * u3 + 3.0f * u2;
        const float h11 = u3 - u2;
        const float r   = h00 * keys[i].*radius + h10 * h * tangent(i) +
                          h01 * keys[i + 1].*radius + h11 * h * tangent(i + 1);
        return std::max(r, 0.002f);
    }

    void SampleProfile(const std::vector<ProfileKey>& keys, float t, float& radiusU, float& radiusV)
    {
        if (t <= keys.front().t)
        {
            radiusU = keys.front().radiusU;
            radiusV = keys.front().radiusV;
            return;
        }
        if (t >= keys.back().t)
        {
            radiusU = keys.back().radiusU;
            radiusV = keys.back().radiusV;
            return;
        }
        size_t i = 0;
        while (i + 2 < keys.size() && keys[i + 1].t < t)
        {
            ++i;
        }
        const float u = (t - keys[i].t) / (keys[i + 1].t - keys[i].t);
        radiusU = HermiteRadius(keys, i, u, &ProfileKey::radiusU);
        radiusV = HermiteRadius(keys, i, u, &ProfileKey::radiusV);
    }

    using InfluenceFunction = std::function<BoneInfluence(float t)>;
    using ColorFunction     = std::function<XMFLOAT3(float t)>;

    // 断面半径の制御点から、両端を半球状に閉じたカプセル形のリング列を作る。
    // 各リングのボーンウェイトと色は、軸方向の位置 t から関数で決める。
    std::vector<LatheRing> BuildCapsuleRings(const std::vector<ProfileKey>& keys, float step,
                                             float startCapScale, float endCapScale, int capRings,
                                             const InfluenceFunction& influenceAt, const ColorFunction& colorAt)
    {
        std::vector<LatheRing> rings;
        const auto addRing = [&](float t, float radiusU, float radiusV)
        {
            rings.push_back({ t, radiusU, radiusV, influenceAt(t), colorAt(t) });
        };

        const ProfileKey& first = keys.front();
        const ProfileKey& last  = keys.back();

        // 始点側のキャップ（極 → 赤道）
        const float startCap = startCapScale * std::min(first.radiusU, first.radiusV);
        for (int j = 0; j < capRings; ++j)
        {
            const float phi = XM_PIDIV2 * (1.0f - static_cast<float>(j) / static_cast<float>(capRings));
            const float c   = std::max(0.0f, std::cos(phi));
            addRing(first.t - startCap * std::sin(phi), first.radiusU * c, first.radiusV * c);
        }

        // 胴体部（一定間隔でリングを置き、半径は制御点から補間）
        const int bodySteps = std::max(1, static_cast<int>(std::ceil((last.t - first.t) / step)));
        for (int j = 0; j <= bodySteps; ++j)
        {
            const float t = Lerp(first.t, last.t, static_cast<float>(j) / static_cast<float>(bodySteps));
            float radiusU = 0.0f;
            float radiusV = 0.0f;
            SampleProfile(keys, t, radiusU, radiusV);
            addRing(t, radiusU, radiusV);
        }

        // 終点側のキャップ（赤道 → 極）
        const float endCap = endCapScale * std::min(last.radiusU, last.radiusV);
        for (int j = 1; j <= capRings; ++j)
        {
            const float phi = XM_PIDIV2 * static_cast<float>(j) / static_cast<float>(capRings);
            const float c   = std::max(0.0f, std::cos(phi));
            addRing(last.t + endCap * std::sin(phi), last.radiusU * c, last.radiusV * c);
        }
        return rings;
    }

    // 回転楕円体のリング列（軸方向の半径 halfLength）。
    std::vector<LatheRing> BuildEllipsoidRings(float halfLength, float radiusU, float radiusV, int ringCount,
                                               const BoneInfluence& influence, const XMFLOAT3& color)
    {
        std::vector<LatheRing> rings;
        for (int j = 0; j <= ringCount; ++j)
        {
            const float phi = XM_PI * static_cast<float>(j) / static_cast<float>(ringCount);
            const float s   = std::max(0.0f, std::sin(phi));
            rings.push_back({ -halfLength * std::cos(phi), radiusU * s, radiusV * s, influence, color });
        }
        return rings;
    }

    // 根元から先端へボーンが連なる「鎖」のウェイト設定。
    // 関節 jointT[i] の前後 blendWidth[i] の範囲で、bones[i] から bones[i+1] へ滑らかにウェイトを移す。
    // この「混ぜる範囲」があるおかげで、関節を曲げても表面が折れずに滑らかにつながる。
    struct BoneChain
    {
        std::vector<int>   bones;
        std::vector<float> jointT;
        std::vector<float> blendWidth;

        BoneInfluence Evaluate(float t) const
        {
            for (size_t j = 0; j < jointT.size(); ++j)
            {
                const float begin = jointT[j] - blendWidth[j];
                const float end   = jointT[j] + blendWidth[j];
                if (t < begin)
                {
                    return BoneInfluence::Single(bones[j]);
                }
                if (t <= end)
                {
                    return BoneInfluence::Blend(bones[j], bones[j + 1], SmoothStep(begin, end, t));
                }
            }
            return BoneInfluence::Single(bones.back());
        }
    };

    void BuildMesh(MeshBuilder& mesh)
    {
        const XMFLOAT3 skin  = SrgbColor(0.96f, 0.78f, 0.64f);
        const XMFLOAT3 hair  = SrgbColor(0.24f, 0.15f, 0.10f);
        const XMFLOAT3 shirt = SrgbColor(0.20f, 0.56f, 0.80f);
        const XMFLOAT3 belt  = SrgbColor(0.28f, 0.19f, 0.12f);
        const XMFLOAT3 pants = SrgbColor(0.17f, 0.21f, 0.34f);
        const XMFLOAT3 shoes = SrgbColor(0.86f, 0.30f, 0.22f);
        const XMFLOAT3 eyes  = SrgbColor(0.06f, 0.06f, 0.08f);

        // ---- 胴体〜首: Hips → Spine → Chest → Neck → Head と縦に連なる 1 本の回転体 ----
        {
            const BoneChain chain{ { Hips, Spine, Chest, Neck, Head },
                                   { 1.12f, 1.34f, 1.54f, 1.64f },
                                   { 0.07f, 0.07f, 0.04f, 0.03f } };
            const std::vector<ProfileKey> profile = {
                //  高さ   左右の半径  前後の半径
                { 0.90f, 0.150f, 0.100f },
                { 1.00f, 0.160f, 0.108f },
                { 1.12f, 0.135f, 0.095f },
                { 1.24f, 0.150f, 0.100f },
                { 1.36f, 0.175f, 0.110f },
                { 1.46f, 0.170f, 0.100f },
                { 1.53f, 0.110f, 0.075f },
                { 1.57f, 0.055f, 0.055f },
                { 1.68f, 0.050f, 0.050f },
            };
            const auto color = [&](float y)
            {
                if (y < 0.985f) { return pants; }
                if (y < 1.030f) { return belt; }
                if (y < 1.545f) { return shirt; }
                return skin;
            };
            const auto rings = BuildCapsuleRings(profile, 0.015f, 0.55f, 1.0f, 6,
                                                 [&](float t) { return chain.Evaluate(t); }, color);
            mesh.AddLathe({ 0.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, rings, 32);
        }

        // ---- 頭（髪・目・鼻も含めて Head ボーンに 100% 追従） ----
        const BoneInfluence head = BoneInfluence::Single(Head);
        mesh.AddLathe({ 0.0f, 1.760f, 0.005f }, { 0.0f, 1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f },
                      BuildEllipsoidRings(0.120f, 0.095f, 0.110f, 20, head, skin), 28);
        mesh.AddLathe({ 0.0f, 1.787f, -0.014f }, { 0.0f, 1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f },
                      BuildEllipsoidRings(0.112f, 0.101f, 0.112f, 20, head, hair), 28);
        for (const Side& side : kSides)
        {
            mesh.AddLathe({ side.sign * 0.035f, 1.775f, 0.095f }, { 0.0f, 0.0f, 1.0f }, { 1.0f, 0.0f, 0.0f },
                          BuildEllipsoidRings(0.016f, 0.016f, 0.016f, 8, head, eyes), 12);
        }
        mesh.AddLathe({ 0.0f, 1.745f, 0.112f }, { 0.0f, 0.0f, 1.0f }, { 1.0f, 0.0f, 0.0f },
                      BuildEllipsoidRings(0.022f, 0.014f, 0.018f, 8, head, skin), 12);

        // ---- 腕: Chest → Shoulder → UpperArm → LowerArm → Hand ----
        for (const Side& side : kSides)
        {
            const float s = side.sign;
            const BoneChain chain{ { Chest, side.shoulder, side.upperArm, side.lowerArm, side.hand },
                                   { 0.00f, 0.15f, 0.43f, 0.68f },
                                   { 0.03f, 0.06f, 0.045f, 0.03f } };
            const std::vector<ProfileKey> profile = {
                // 肩からの距離  上下の半径  前後の半径
                { 0.06f, 0.060f, 0.060f },
                { 0.15f, 0.058f, 0.058f },
                { 0.28f, 0.048f, 0.050f },
                { 0.42f, 0.038f, 0.040f },
                { 0.52f, 0.042f, 0.044f },
                { 0.66f, 0.030f, 0.036f },
                { 0.69f, 0.028f, 0.034f },
            };
            const auto color = [&](float t) { return t < 0.27f ? shirt : skin; }; // 半袖
            const auto rings = BuildCapsuleRings(profile, 0.012f, 1.0f, 1.0f, 5,
                                                 [&](float t) { return chain.Evaluate(t); }, color);
            mesh.AddLathe({ s * 0.04f, 1.48f, 0.0f }, { s, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, rings, 20);

            // 手（Hand ボーンに 100% 追従）
            mesh.AddLathe({ s * 0.795f, 1.48f, 0.0f }, { s, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f },
                          BuildEllipsoidRings(0.085f, 0.026f, 0.048f, 12, BoneInfluence::Single(side.hand), skin), 16);
        }

        // ---- 脚: Hips → UpperLeg → LowerLeg → Foot ----
        for (const Side& side : kSides)
        {
            const float s = side.sign;
            const BoneChain chain{ { Hips, side.upperLeg, side.lowerLeg, side.foot },
                                   { 0.00f, 0.43f, 0.85f },
                                   { 0.07f, 0.05f, 0.03f } };
            const std::vector<ProfileKey> profile = {
                // 股関節からの距離  左右の半径  前後の半径
                { -0.02f, 0.078f, 0.080f },
                {  0.06f, 0.082f, 0.085f },
                {  0.22f, 0.070f, 0.074f },
                {  0.42f, 0.052f, 0.056f },
                {  0.52f, 0.058f, 0.063f },
                {  0.72f, 0.044f, 0.047f },
                {  0.84f, 0.040f, 0.042f },
            };
            const auto rings = BuildCapsuleRings(profile, 0.015f, 0.8f, 0.8f, 5,
                                                 [&](float t) { return chain.Evaluate(t); },
                                                 [&](float) { return pants; });
            mesh.AddLathe({ s * 0.09f, 0.95f, 0.0f }, { 0.0f, -1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, rings, 20);

            // 靴（Foot ボーンに 100% 追従）
            mesh.AddLathe({ s * 0.09f, 0.048f, 0.045f }, { 0.0f, 0.0f, 1.0f }, { 1.0f, 0.0f, 0.0f },
                          BuildEllipsoidRings(0.13f, 0.052f, 0.048f, 14, BoneInfluence::Single(side.foot), shoes), 16);
        }
    }

    // =========================================================================
    // アニメーション
    //   各ポーズ関数は「時刻 t のポーズ」を返す。これを 30fps でサンプリングして
    //   キーフレームにベイクし、実行時はキーフレーム間を補間して再生する。
    //   回転の向き（DirectXMath の左手系・行ベクトル）:
    //     下向きのボーン（脚）  : X 軸回り - で前へ振り出す / + で後ろへ（膝を曲げる向き）
    //     上向きのボーン（背骨）: X 軸回り + で前へ倒れる
    //     左腕 (-X 向き)        : Z 軸回り + で下ろす / Y 軸回り + で前へ曲げる
    //     右腕 (+X 向き)        : Z 軸回り - で下ろす / Y 軸回り - で前へ曲げる
    // =========================================================================
    using PoseFunction = void (*)(float time, Pose& pose);

    // 周期 1 の座標 x で、center を中心に幅 width のなめらかな山を作る（周期境界をまたいでも連続）。
    float PeriodicBump(float x, float center, float width)
    {
        float d = x - center;
        d -= std::round(d);
        return std::exp(-(d * d) / (width * width));
    }

    // 歩く（1 周期 1.1 秒）。左足のかかとが着地する瞬間を位相 0 とする。
    void WalkPose(float time, Pose& pose)
    {
        constexpr float kCycle = 1.1f;
        const float phase = time / kCycle;
        const float p     = XM_2PI * phase;

        // 腰: 両足が着いた瞬間に最も低く、片足立ちで最も高い。骨盤は脚の振りに合わせてひねる。
        pose[Hips].translation.y += -0.03f - 0.025f * std::cos(2.0f * p);
        pose[Hips].rotation = Euler(0.0f, 6.0f * std::cos(p), 2.0f * std::sin(p));
        // 上半身は骨盤と逆にひねってバランスを取る。頭はなるべく正面を向いたまま。
        pose[Spine].rotation = Euler(3.0f, -3.0f * std::cos(p), -1.0f * std::sin(p));
        pose[Chest].rotation = Euler(2.0f, -7.0f * std::cos(p), -1.0f * std::sin(p));
        pose[Neck].rotation  = Euler(-2.0f, 2.0f * std::cos(p), 0.0f);
        pose[Head].rotation  = Euler(-3.0f + 1.5f * std::cos(2.0f * p), 2.0f * std::cos(p), 0.0f);

        for (int i = 0; i < 2; ++i)
        {
            const Side& side = kSides[i];
            const float s    = side.sign;

            // 脚ごとの位相（右脚は半周期遅れ）。q = 0 でかかと着地、q = 0.6 付近でつま先が地面を離れる。
            const float q  = std::fmod(phase + (i == 0 ? 0.0f : 0.5f), 1.0f);
            const float qp = XM_2PI * q;

            const float hipFlex  = 4.0f + 22.0f * std::cos(qp); // 股関節の屈曲（+ で脚が前）
            const float kneeFlex = 4.0f + 14.0f * PeriodicBump(q, 0.13f, 0.08f)   // 着地の衝撃を吸収
                                        + 58.0f * PeriodicBump(q, 0.72f, 0.13f);  // 脚を振り出すとき大きく曲げる
            const float toePitch = -12.0f * PeriodicBump(q, 0.00f, 0.07f)         // 着地: つま先を上げる
                                 + 18.0f * PeriodicBump(q, 0.62f, 0.06f);         // 蹴り出し: つま先を下げる

            pose[side.upperLeg].rotation = Euler(-hipFlex, 0.0f, 0.0f);
            pose[side.lowerLeg].rotation = Euler(kneeFlex, 0.0f, 0.0f);
            // 足首はすねの傾きを打ち消して、足裏を地面とほぼ平行に保つ。
            pose[side.foot].rotation = Euler(hipFlex - kneeFlex + toePitch, 0.0f, 0.0f);

            // 腕: 同じ側の脚と逆位相で前後に振る（+ で前）。
            const float armSwing = -18.0f * std::cos(qp);
            pose[side.shoulder].rotation = Euler(0.0f, 0.0f, -s * 8.0f);        // 鎖骨を少し下げる
            pose[side.upperArm].rotation = Euler(-armSwing, 0.0f, -s * 66.0f);  // 腕を下ろしてから前後に振る
            pose[side.lowerArm].rotation = Euler(0.0f, -s * (20.0f + 0.6f * std::max(0.0f, armSwing)), 0.0f);
            pose[side.hand].rotation     = Euler(0.0f, 0.0f, -s * 5.0f);
        }
    }

    // 手を振る（1 周期 2 秒。その間に 4 回振る）。
    void WavePose(float time, Pose& pose)
    {
        constexpr float kCycle = 2.0f;
        const float p    = XM_2PI * time / kCycle;
        const float wave = std::sin(4.0f * p);

        // 体全体をゆっくり左右に揺らす
        pose[Hips].translation.x += 0.015f * std::sin(p);
        pose[Hips].translation.y += -0.01f;
        pose[Hips].rotation  = Euler(0.0f, 0.0f, 2.0f * std::sin(p));
        pose[Spine].rotation = Euler(1.0f, 4.0f, -1.5f * std::sin(p));
        pose[Chest].rotation = Euler(1.5f * std::sin(2.0f * p), 4.0f, -1.0f * std::sin(p));
        pose[Neck].rotation  = Euler(0.0f, 5.0f, 0.0f);
        pose[Head].rotation  = Euler(-4.0f, 10.0f, -6.0f + 2.0f * wave); // 振っている手の方へ首をかしげる

        // 左腕: 下ろして軽く肘を曲げる
        pose[LeftShoulder].rotation = Euler(0.0f, 0.0f, 8.0f);
        pose[LeftUpperArm].rotation = Euler(-5.0f, 0.0f, 68.0f);
        pose[LeftLowerArm].rotation = Euler(0.0f, 15.0f, 0.0f);

        // 右腕: 上げて肘から先を左右に振る
        pose[RightShoulder].rotation = Euler(0.0f, 0.0f, 12.0f);
        pose[RightUpperArm].rotation = Euler(20.0f, 0.0f, 30.0f);
        pose[RightLowerArm].rotation = Euler(0.0f, 0.0f, 75.0f + 25.0f * wave);
        pose[RightHand].rotation     = Euler(0.0f, 0.0f, 15.0f * std::sin(4.0f * p - 0.8f));

        // 脚: 腰の揺れを打ち消して足をまっすぐ下ろし、右膝を少し緩める
        pose[LeftUpperLeg].rotation  = Euler(-2.0f, 0.0f, -2.0f * std::sin(p));
        pose[LeftLowerLeg].rotation  = Euler(4.0f, 0.0f, 0.0f);
        pose[LeftFoot].rotation      = Euler(-2.0f, 0.0f, 0.0f);
        pose[RightUpperLeg].rotation = Euler(-8.0f, -5.0f, -2.0f * std::sin(p));
        pose[RightLowerLeg].rotation = Euler(12.0f, 0.0f, 0.0f);
        pose[RightFoot].rotation     = Euler(-4.0f, 5.0f, 0.0f);
    }

    // ジャンピングジャック（1 周期 1 秒）。手足を開いて閉じる間に 2 回跳ぶ。
    void JumpingJackPose(float time, Pose& pose)
    {
        constexpr float kCycle = 1.0f;
        const float p    = XM_2PI * time / kCycle;
        const float open = 0.5f - 0.5f * std::cos(p);    // 0: 閉じる → 1: 開く
        const float air  = std::abs(std::sin(p));         // 跳んでいる度合い
        const float land = std::cos(p) * std::cos(p);     // 着地して膝を曲げている度合い

        pose[Hips].translation.y += 0.07f * air - 0.03f * land;
        pose[Spine].rotation = Euler(2.0f * land, 0.0f, 0.0f);
        pose[Chest].rotation = Euler(-2.0f * open, 0.0f, 0.0f);
        pose[Head].rotation  = Euler(-4.0f * open + 3.0f * land, 0.0f, 0.0f);

        for (const Side& side : kSides)
        {
            const float s      = side.sign;
            const float knee   = 5.0f + 25.0f * land;
            const float legOut = 13.0f * open;

            // 脚を左右に開き（ロール）、膝を曲げる。足は開いた分だけ戻して地面と平行に保つ。
            pose[side.upperLeg].rotation = Euler(-0.5f * knee, 0.0f, s * legOut);
            pose[side.lowerLeg].rotation = Euler(knee, 0.0f, 0.0f);
            pose[side.foot].rotation     = Euler(-0.5f * knee, 0.0f, -s * legOut);

            // 腕を体の横から頭上まで振り上げる（左腕基準の角度: + で下、- で上）。
            const float armRoll = Lerp(68.0f, -78.0f, open);
            pose[side.shoulder].rotation = Euler(0.0f, 0.0f, -s * Lerp(6.0f, -18.0f, open));
            pose[side.upperArm].rotation = Euler(0.0f, 0.0f, -s * armRoll);
            pose[side.lowerArm].rotation = Euler(0.0f, -s * 12.0f, 0.0f);
        }
    }

    // ポーズ関数を一定間隔でサンプリングしてキーフレームアニメーションにする（ベイク）。
    AnimationClip BakeClip(const Skeleton& skeleton, const char* name, float duration, float sampleRate,
                           PoseFunction poseFunction)
    {
        AnimationClip clip(name, duration, true);
        const int frameCount = std::max(1, static_cast<int>(std::lround(duration * sampleRate)));
        for (int frame = 0; frame <= frameCount; ++frame)
        {
            const float time = duration * static_cast<float>(frame) / static_cast<float>(frameCount);
            Pose pose = skeleton.BindPose();
            if (poseFunction)
            {
                poseFunction(time, pose);
            }
            clip.AddKeyframe(time, pose);
        }
        return clip;
    }
} // namespace

CharacterModel CreateHumanoidCharacter()
{
    CharacterModel model;
    BuildSkeleton(model.skeleton);

    MeshBuilder mesh;
    BuildMesh(mesh);
    model.vertices = std::move(mesh.vertices);
    model.indices  = std::move(mesh.indices);

    constexpr float kSampleRate = 30.0f; // 30fps でキーフレームにベイクする
    model.clips.push_back(BakeClip(model.skeleton, "バインドポーズ (Tポーズ)", 1.0f, 1.0f, nullptr));
    model.clips.push_back(BakeClip(model.skeleton, "歩く", 1.1f, kSampleRate, WalkPose));
    model.clips.push_back(BakeClip(model.skeleton, "手を振る", 2.0f, kSampleRate, WavePose));
    model.clips.push_back(BakeClip(model.skeleton, "ジャンピングジャック", 1.0f, kSampleRate, JumpingJackPose));
    return model;
}
