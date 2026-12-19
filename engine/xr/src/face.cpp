// Parts of this file are ported from Godot Engine (MIT); see THIRD_PARTY.md.

#include "slash/xr/face.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace slash::xr {

namespace {

constexpr std::array<std::string_view, kFaceShapeCount> kNames{{
    "EyeLookOutRight",
    "EyeLookInRight",
    "EyeLookUpRight",
    "EyeLookDownRight",
    "EyeLookOutLeft",
    "EyeLookInLeft",
    "EyeLookUpLeft",
    "EyeLookDownLeft",
    "EyeClosedRight",
    "EyeClosedLeft",
    "EyeSquintRight",
    "EyeSquintLeft",
    "EyeWideRight",
    "EyeWideLeft",
    "EyeDilationRight",
    "EyeDilationLeft",
    "EyeConstrictRight",
    "EyeConstrictLeft",
    "BrowPinchRight",
    "BrowPinchLeft",
    "BrowLowererRight",
    "BrowLowererLeft",
    "BrowInnerUpRight",
    "BrowInnerUpLeft",
    "BrowOuterUpRight",
    "BrowOuterUpLeft",
    "NoseSneerRight",
    "NoseSneerLeft",
    "NasalDilationRight",
    "NasalDilationLeft",
    "NasalConstrictRight",
    "NasalConstrictLeft",
    "CheekSquintRight",
    "CheekSquintLeft",
    "CheekPuffRight",
    "CheekPuffLeft",
    "CheekSuckRight",
    "CheekSuckLeft",
    "JawOpen",
    "MouthClosed",
    "JawRight",
    "JawLeft",
    "JawForward",
    "JawBackward",
    "JawClench",
    "JawMandibleRaise",
    "LipSuckUpperRight",
    "LipSuckUpperLeft",
    "LipSuckLowerRight",
    "LipSuckLowerLeft",
    "LipSuckCornerRight",
    "LipSuckCornerLeft",
    "LipFunnelUpperRight",
    "LipFunnelUpperLeft",
    "LipFunnelLowerRight",
    "LipFunnelLowerLeft",
    "LipPuckerUpperRight",
    "LipPuckerUpperLeft",
    "LipPuckerLowerRight",
    "LipPuckerLowerLeft",
    "MouthUpperUpRight",
    "MouthUpperUpLeft",
    "MouthLowerDownRight",
    "MouthLowerDownLeft",
    "MouthUpperDeepenRight",
    "MouthUpperDeepenLeft",
    "MouthUpperRight",
    "MouthUpperLeft",
    "MouthLowerRight",
    "MouthLowerLeft",
    "MouthCornerPullRight",
    "MouthCornerPullLeft",
    "MouthCornerSlantRight",
    "MouthCornerSlantLeft",
    "MouthFrownRight",
    "MouthFrownLeft",
    "MouthStretchRight",
    "MouthStretchLeft",
    "MouthDimpleRight",
    "MouthDimpleLeft",
    "MouthRaiserUpper",
    "MouthRaiserLower",
    "MouthPressRight",
    "MouthPressLeft",
    "MouthTightenerRight",
    "MouthTightenerLeft",
    "TongueOut",
    "TongueUp",
    "TongueDown",
    "TongueRight",
    "TongueLeft",
    "TongueRoll",
    "TongueBlendDown",
    "TongueCurlUp",
    "TongueSquish",
    "TongueFlat",
    "TongueTwistRight",
    "TongueTwistLeft",
    "SoftPalateClose",
    "ThroatSwallow",
    "NeckFlexRight",
    "NeckFlexLeft",
    "EyeClosed",
    "EyeWide",
    "EyeSquint",
    "EyeDilation",
    "EyeConstrict",
    "BrowDownRight",
    "BrowDownLeft",
    "BrowDown",
    "BrowUpRight",
    "BrowUpLeft",
    "BrowUp",
    "NoseSneer",
    "NasalDilation",
    "NasalConstrict",
    "CheekPuff",
    "CheekSuck",
    "CheekSquint",
    "LipSuckUpper",
    "LipSuckLower",
    "LipSuck",
    "LipFunnelUpper",
    "LipFunnelLower",
    "LipFunnel",
    "LipPuckerUpper",
    "LipPuckerLower",
    "LipPucker",
    "MouthUpperUp",
    "MouthLowerDown",
    "MouthOpen",
    "MouthRight",
    "MouthLeft",
    "MouthSmileRight",
    "MouthSmileLeft",
    "MouthSmile",
    "MouthSadRight",
    "MouthSadLeft",
    "MouthSad",
    "MouthStretch",
    "MouthDimple",
    "MouthTightener",
    "MouthPress",
}};

struct NameEntry {
    std::size_t shape = 0;
    std::array<std::string_view, 4> names{};
};
constexpr std::array<NameEntry, 143> kNameTable{{
    {0, {"eyelookoutright", "eyerightright", "eyeslookoutr"}},
    {1, {"eyelookinright", "eyerightleft", "eyeslookinr"}},
    {2, {"eyelookupright", "eyerightlookup", "eyeslookupr"}},
    {3, {"eyelookdownright", "eyerightlookdown", "eyeslookdownr"}},
    {4, {"eyelookoutleft", "eyeleftleft", "eyeslookoutl"}},
    {5, {"eyelookinleft", "eyeleftright", "eyeslookinl"}},
    {6, {"eyelookupleft", "eyeleftlookup", "eyeslookupl"}},
    {7, {"eyelookdownleft", "eyeleftlookdown", "eyeslookdownl"}},
    {8, {"eyeclosedright", "eyeblinkright", "eyerightblink", "eyesclosedr"}},
    {9, {"eyeclosedleft", "eyeblinkleft", "eyeleftblink", "eyesclosedl"}},
    {10, {"eyesquintright", "eyessquintr"}},
    {11, {"eyesquintleft", "eyessquintl"}},
    {12, {"eyewideright", "eyerightwide", "eyeswidenr"}},
    {13, {"eyewideleft", "eyeleftwide", "eyeswidenl"}},
    {14, {"eyedilationright", "eyerightdilation"}},
    {15, {"eyedilationleft", "eyeleftdilation"}},
    {16, {"eyeconstrictright", "eyerightconstrict"}},
    {17, {"eyeconstrictleft", "eyeleftconstrict"}},
    {18, {"browpinchright"}},
    {19, {"browpinchleft"}},
    {20, {"browlowererright"}},
    {21, {"browlowererleft"}},
    {22, {"browinnerupright", "innerbrowraiserr"}},
    {23, {"browinnerupleft", "innerbrowraiserl"}},
    {24, {"browouterupright", "outerbrowraiserr"}},
    {25, {"browouterupleft", "outerbrowraiserl"}},
    {26, {"nosesneerright", "nosewrinklerr"}},
    {27, {"nosesneerleft", "nosewrinklerl"}},
    {28, {"nasaldilationright"}},
    {29, {"nasaldilationleft"}},
    {30, {"nasalconstrictright"}},
    {31, {"nasalconstrictleft"}},
    {32, {"cheeksquintright", "cheekraiserr"}},
    {33, {"cheeksquintleft", "cheekraiserl"}},
    {34, {"cheekpuffright", "cheekpuffr"}},
    {35, {"cheekpuffleft", "cheekpuffl"}},
    {36, {"cheeksuckright", "cheeksuckr"}},
    {37, {"cheeksuckleft", "cheeksuckl"}},
    {38, {"jawopen", "jawdrop"}},
    {39, {"mouthclosed", "mouthclose", "mouthapeshape", "lipstoward"}},
    {40, {"jawright", "jawsidewaysright"}},
    {41, {"jawleft", "jawsidewaysleft"}},
    {42, {"jawforward", "jawthrust"}},
    {43, {"jawbackward"}},
    {44, {"jawclench"}},
    {45, {"jawmandibleraise"}},
    {46, {"lipsuckupperright", "lipsuckrt"}},
    {47, {"lipsuckupperleft", "lipsucklt"}},
    {48, {"lipsucklowerright", "lipsuckrb"}},
    {49, {"lipsucklowerleft", "lipsucklb"}},
    {50, {"lipsuckcornerright"}},
    {51, {"lipsuckcornerleft"}},
    {52, {"lipfunnelupperright", "lipfunnelerrt"}},
    {53, {"lipfunnelupperleft", "lipfunnelerlt"}},
    // Meta's lower funnel names: the table this is ported from repeats lip suck's two here.
    {54, {"lipfunnellowerright", "lipfunnelerrb"}},
    {55, {"lipfunnellowerleft", "lipfunnelerlb"}},
    {56, {"lippuckerupperright"}},
    {57, {"lippuckerupperleft"}},
    {58, {"lippuckerlowerright"}},
    {59, {"lippuckerlowerleft"}},
    {60, {"mouthupperupright", "upperlipraiserr"}},
    {61, {"mouthupperupleft", "upperlipraiserl"}},
    {62, {"mouthlowerdownright", "mouthlowerupright", "lowerlipdepressorr"}},
    {63, {"mouthlowerdownleft", "mouthlowerupleft", "lowerlipdepressorl"}},
    {64, {"mouthupperdeepenright"}},
    {65, {"mouthupperdeepenleft"}},
    {66, {"mouthupperright"}},
    {67, {"mouthupperleft"}},
    {68, {"mouthlowerright"}},
    {69, {"mouthlowerleft"}},
    {70, {"mouthcornerpullright"}},
    {71, {"mouthcornerpullleft"}},
    {72, {"mouthcornerslantright"}},
    {73, {"mouthcornerslantleft"}},
    {74, {"mouthfrownright", "lipcornerdepressorr"}},
    {75, {"mouthfrownleft", "lipcornerdepressorl"}},
    {76, {"mouthstretchright", "lipstretcherr"}},
    {77, {"mouthstretchleft", "lipstretcherl"}},
    {78, {"mouthdimplerright", "mouthdimpleright", "dimplerr"}},
    {79, {"mouthdimplerleft", "mouthdimpleleft", "dimplerl"}},
    {80, {"mouthraiserupper", "mouthshrugupper", "chinraisert"}},
    {81,
     {"mouthraiserlower", "mouthshruglower", "mouthloweroverlay",
      "chinraiserb"}},
    {82, {"mouthpressright", "lippressorr"}},
    {83, {"mouthpressleft", "lippressorl"}},
    {84, {"mouthtightenerright", "liptightenerr"}},
    {85, {"mouthtightenerleft", "liptightenerl"}},
    {86, {"tongueout", "tonguelongstep2"}},
    {87, {"tongueup"}},
    {88, {"tonguedown"}},
    {89, {"tongueright"}},
    {90, {"tongueleft"}},
    {91, {"tongueroll"}},
    {92, {"tongueblenddown"}},
    {93, {"tonguecurlup"}},
    {94, {"tonguesquish"}},
    {95, {"tongueflat"}},
    {96, {"tonguetwistright"}},
    {97, {"tonguetwistleft"}},
    {98, {"softpalateclose"}},
    {99, {"throatswallow"}},
    {100, {"neckflexright"}},
    {101, {"neckflexleft"}},
    {102, {"eyeclosed"}},
    {103, {"eyewide"}},
    {104, {"eyesquint"}},
    {105, {"eyedilation"}},
    {106, {"eyeconstrict"}},
    {107, {"browdownright", "browlowererr"}},
    {108, {"browdownleft", "browlowererl"}},
    {109, {"browdown"}},
    {110, {"browupright"}},
    {111, {"browupleft"}},
    {112, {"browup"}},
    {113, {"nosesneer"}},
    {114, {"nasaldilation"}},
    {115, {"nasalconstrict"}},
    {116, {"cheekpuff"}},
    {117, {"cheeksuck"}},
    {118, {"cheeksquint"}},
    {119, {"lipsuckupper", "mouthrollupper", "mouthupperinside"}},
    {120, {"lipsucklower", "mouthrolllower", "mouthlowerinside"}},
    {121, {"lipsuck"}},
    {122, {"lipfunnelupper", "mouthupperoverturn"}},
    {123, {"lipfunnellower", "mouthloweroverturn"}},
    {124, {"lipfunnel", "mouthfunnel"}},
    {125, {"lippuckerupper"}},
    {126, {"lippuckerlower"}},
    {127, {"lippucker", "mouthpucker", "mouthpout"}},
    {128, {"mouthupperup"}},
    {129, {"mouthlowerdown"}},
    {130, {"mouthopen"}},
    {131, {"mouthright"}},
    {132, {"mouthleft"}},
    {133, {"mouthsmileright", "lipcornerpullerr"}},
    {134, {"mouthsmileleft", "lipcornerpullerl"}},
    {135, {"mouthsmile"}},
    {136, {"mouthsadright"}},
    {137, {"mouthsadleft"}},
    {138, {"mouthsad"}},
    {139, {"mouthstretch"}},
    {140, {"mouthdimple"}},
    {141, {"mouthtightener"}},
    {142, {"mouthpress"}},
}};

struct BlendedEntry {
    std::size_t shape = 0;
    std::array<int, 4> parts{};
};
constexpr std::array<BlendedEntry, 41> kBlended{{
    {102, {8, 9, -1, -1}},
    {103, {12, 13, -1, -1}},
    {104, {10, 11, -1, -1}},
    {105, {14, 15, -1, -1}},
    {106, {16, 17, -1, -1}},
    {107, {20, 18, -1, -1}},
    {108, {21, 19, -1, -1}},
    {109, {20, 18, 21, 19}},
    {110, {22, 24, -1, -1}},
    {111, {23, 25, -1, -1}},
    {112, {22, 24, 23, 25}},
    {113, {26, 27, -1, -1}},
    {114, {28, 29, -1, -1}},
    {115, {30, 31, -1, -1}},
    {116, {34, 35, -1, -1}},
    {117, {36, 37, -1, -1}},
    {118, {32, 33, -1, -1}},
    {119, {46, 47, -1, -1}},
    {120, {48, 49, -1, -1}},
    {121, {46, 47, 48, 49}},
    {122, {52, 53, -1, -1}},
    {123, {54, 55, -1, -1}},
    {124, {52, 53, 54, 55}},
    {125, {56, 57, -1, -1}},
    {126, {58, 59, -1, -1}},
    {127, {56, 57, 58, 59}},
    {128, {60, 61, -1, -1}},
    {129, {62, 63, -1, -1}},
    {130, {60, 61, 62, 63}},
    {131, {66, 68, -1, -1}},
    {132, {67, 69, -1, -1}},
    {133, {70, 72, -1, -1}},
    {134, {71, 73, -1, -1}},
    {135, {70, 72, 71, 73}},
    {136, {74, 76, -1, -1}},
    {137, {75, 77, -1, -1}},
    {138, {74, 76, 75, 77}},
    {139, {76, 77, -1, -1}},
    {140, {78, 79, -1, -1}},
    {141, {84, 85, -1, -1}},
    {142, {82, 83, -1, -1}},
}};

struct Parts {
    std::array<std::size_t, 4> shapes{};
    std::size_t count = 0;
};

const std::array<Parts, kFaceShapeCount>& parts_table() {
    static const std::array<Parts, kFaceShapeCount> kParts = [] {
        std::array<Parts, kFaceShapeCount> out{};
        for (const BlendedEntry& entry : kBlended) {
            Parts& parts = out.at(entry.shape);
            for (const int part : entry.parts) {
                if (part >= 0) {
                    parts.shapes.at(parts.count++) = static_cast<std::size_t>(part);
                }
            }
        }
        return out;
    }();
    return kParts;
}

}

std::string_view face_shape_name(std::size_t shape) {
    return shape < kNames.size() ? kNames.at(shape) : std::string_view{};
}

std::optional<std::size_t> face_shape_named(std::string_view name) {
    std::string key;
    key.reserve(name.size());
    for (const char c : name) {
        if (c != '_') {
            key.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
    }
    for (const NameEntry& entry : kNameTable) {
        for (const std::string_view candidate : entry.names) {
            if (candidate.empty()) {
                break;
            }
            if (key == candidate) {
                return entry.shape;
            }
        }
    }
    return std::nullopt;
}

std::span<const std::size_t> face_shape_parts(std::size_t shape) {
    if (shape >= kFaceShapeCount) {
        return {};
    }
    const Parts& parts = parts_table().at(shape);
    return std::span<const std::size_t>(parts.shapes).first(parts.count);
}

std::map<std::string, std::size_t> face_blend_mapping(std::span<const std::string> names) {
    std::map<std::size_t, std::string> found;
    for (const std::string& name : names) {
        if (const std::optional<std::size_t> shape = face_shape_named(name)) {
            found[*shape] = name;
        }
    }
    for (const BlendedEntry& entry : kBlended) {
        const bool all = std::ranges::all_of(entry.parts, [&](int part) {
            return part < 0 || found.contains(static_cast<std::size_t>(part));
        });
        if (all) {
            found.erase(entry.shape);
        }
    }
    std::map<std::string, std::size_t> out;
    for (auto& [shape, name] : found) {
        out.emplace(std::move(name), shape);
    }
    return out;
}

void fill_blended_shapes(std::span<float, kFaceShapeCount> weights,
                         std::span<bool, kFaceShapeCount> given) {
    std::array<float, kFaceShapeCount> sums{};
    std::array<float, kFaceShapeCount> counts{};
    for (const BlendedEntry& entry : kBlended) {
        if (!given[entry.shape]) {
            continue;
        }
        for (const int part : entry.parts) {
            if (part >= 0 && !given[static_cast<std::size_t>(part)]) {
                sums.at(static_cast<std::size_t>(part)) += weights[entry.shape];
                counts.at(static_cast<std::size_t>(part)) += 1.0F;
            }
        }
    }
    for (std::size_t shape = 0; shape < kFaceShapeCount; ++shape) {
        if (counts.at(shape) > 0.0F) {
            weights[shape] = sums.at(shape) / counts.at(shape);
            given[shape] = true;
        }
    }
    for (const BlendedEntry& entry : kBlended) {
        if (given[entry.shape]) {
            continue;
        }
        float sum = 0.0F;
        float count = 0.0F;
        bool all = true;
        for (const int part : entry.parts) {
            if (part >= 0) {
                all = all && given[static_cast<std::size_t>(part)];
                sum += weights[static_cast<std::size_t>(part)];
                count += 1.0F;
            }
        }
        if (all) {
            weights[entry.shape] = sum / count;
            given[entry.shape] = true;
        }
    }
}

}
