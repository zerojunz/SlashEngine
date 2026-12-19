#include "prop_kinds.hpp"

#include <array>

// The 16 built-in prop kinds (prop.hpp), each a model recipe with a "prop" block, in the canonical
// form `slash-cli scene format` writes. They stand on y = 0 with their origin at the middle of
// their footprint, have the points "top" and "ground", and a part ending in "-convcolonly"
// that is their collision. Their materials hold placeholder colors for the word each slot starts
// as; props written from them get material files of their own.
namespace slash::scene3d::detail {

namespace {

constexpr std::string_view kCrate = R"json({
  "checks": {
    "max_triangles": 700
  },
  "format": 1,
  "materials": {
    "body": {
      "albedo_color": [0.55, 0.38, 0.22, 1.0],
      "roughness": 0.8
    },
    "trim": {
      "albedo_color": [0.2, 0.2, 0.22, 1.0],
      "metallic": 1.0,
      "roughness": 0.45
    }
  },
  "parameters": {
    "band": 0.06,
    "depth": 0.8,
    "height": 0.7,
    "plank": 0.05,
    "width": 0.8
  },
  "parts": [
    {
      "bevel": 0.01,
      "bevel_segments": 1,
      "material": "body",
      "name": "body",
      "position": [0, "=height / 2", 0],
      "shape": "box",
      "size": ["=width", "=height", "=depth"]
    },
    {
      "array": {
        "count": 2,
        "position": [0, "=height - plank", 0]
      },
      "material": "body",
      "name": "rims",
      "position": [0, "=plank / 2", 0],
      "shape": "box",
      "size": ["=width + 0.02", "=plank", "=depth + 0.02"]
    },
    {
      "array": {
        "count": 2,
        "position": ["=width - plank", 0, 0]
      },
      "material": "body",
      "name": "posts",
      "position": ["=-width / 2 + plank * 0.5", "=height / 2", "=-depth / 2 + plank * 0.5"],
      "shape": "box",
      "size": ["=plank * 1.2", "=height", "=plank * 1.2"]
    },
    {
      "array": {
        "count": 2,
        "position": ["=width - plank", 0, 0]
      },
      "material": "body",
      "name": "posts_back",
      "position": ["=-width / 2 + plank * 0.5", "=height / 2", "=depth / 2 - plank * 0.5"],
      "shape": "box",
      "size": ["=plank * 1.2", "=height", "=plank * 1.2"]
    },
    {
      "material": "body",
      "name": "collision-convcolonly",
      "position": [0, "=height / 2", 0],
      "shape": "box",
      "size": ["=width", "=height", "=depth"]
    }
  ],
  "points": [
    {
      "name": "top",
      "position": [0, "=height", 0]
    },
    {
      "name": "ground",
      "position": [0, 0, 0]
    }
  ],
  "prop": {
    "extras": {
      "bands": {
        "array": {
          "count": 2,
          "position": [0, "=height * 0.4", 0]
        },
        "material": "trim",
        "name": "bands",
        "position": [0, "=height * 0.3", 0],
        "shape": "box",
        "size": ["=width + 0.03", "=band", "=depth + 0.03"]
      }
    },
    "group": "containers",
    "primary": "body",
    "ranges": {
      "depth": [0.5, 1.2],
      "height": [0.4, 1.1],
      "width": [0.5, 1.2]
    },
    "slots": {
      "body": "wood",
      "trim": "iron"
    },
    "words": {
      "iron bands": {
        "add": ["bands"]
      }
    }
  }
}
)json";

constexpr std::string_view kBarrel = R"json({
  "checks": {
    "max_triangles": 800
  },
  "format": 1,
  "materials": {
    "body": {
      "albedo_color": [0.55, 0.38, 0.22, 1.0],
      "roughness": 0.8
    },
    "hoops": {
      "albedo_color": [0.2, 0.2, 0.22, 1.0],
      "metallic": 1.0,
      "roughness": 0.45
    }
  },
  "parameters": {
    "bulge": 0.04,
    "height": 0.9,
    "radius": 0.35
  },
  "parts": [
    {
      "material": "body",
      "mode": "spin",
      "name": "body",
      "polygon": [
        [0, 0],
        ["=radius * 0.82", 0],
        ["=radius * 0.93", "=height * 0.2"],
        ["=radius + bulge", "=height * 0.5"],
        ["=radius * 0.93", "=height * 0.8"],
        ["=radius * 0.82", "=height"],
        [0, "=height"]
      ],
      "shape": "polygon",
      "spin_sides": 14
    },
    {
      "height": "=height",
      "material": "body",
      "name": "collision-convcolonly",
      "position": [0, "=height / 2", 0],
      "radius": "=radius + bulge",
      "shape": "cylinder",
      "sides": 12
    }
  ],
  "points": [
    {
      "name": "top",
      "position": [0, "=height", 0]
    },
    {
      "name": "ground",
      "position": [0, 0, 0]
    }
  ],
  "prop": {
    "extras": {
      "hoops": {
        "array": {
          "count": 2,
          "position": [0, "=height * 0.7", 0]
        },
        "inner_radius": "=radius * 0.88",
        "material": "hoops",
        "name": "hoops",
        "outer_radius": "=radius * 0.88 + 0.045",
        "position": [0, "=height * 0.15", 0],
        "ring_sides": 4,
        "shape": "torus",
        "sides": 12
      },
      "hoops_mid": {
        "array": {
          "count": 2,
          "position": [0, "=height * 0.3", 0]
        },
        "inner_radius": "=radius * 0.95",
        "material": "hoops",
        "name": "hoops_mid",
        "outer_radius": "=radius * 0.95 + 0.045",
        "position": [0, "=height * 0.35", 0],
        "ring_sides": 4,
        "shape": "torus",
        "sides": 12
      }
    },
    "group": "containers",
    "primary": "body",
    "ranges": {
      "height": [0.6, 1.2],
      "radius": [0.25, 0.5]
    },
    "slots": {
      "body": "wood",
      "hoops": "iron"
    },
    "words": {
      "iron hoops": {
        "add": ["hoops", "hoops_mid"]
      }
    }
  }
}
)json";

constexpr std::string_view kChest = R"json({
  "checks": {
    "max_triangles": 900
  },
  "format": 1,
  "materials": {
    "body": {
      "albedo_color": [0.55, 0.38, 0.22, 1.0],
      "roughness": 0.8
    },
    "trim": {
      "albedo_color": [0.2, 0.2, 0.22, 1.0],
      "metallic": 1.0,
      "roughness": 0.45
    }
  },
  "parameters": {
    "depth": 0.55,
    "height": 0.55,
    "wall": 0.04,
    "width": 0.9
  },
  "parts": [
    {
      "bevel": 0.01,
      "bevel_segments": 1,
      "children": [
        {
          "material": "body",
          "name": "hollow",
          "operation": "subtraction",
          "position": [0, "=wall", 0],
          "shape": "box",
          "size": ["=width - wall * 2", "=height * 0.62", "=depth - wall * 2"]
        }
      ],
      "material": "body",
      "name": "body",
      "position": [0, "=height * 0.31", 0],
      "shape": "box",
      "size": ["=width", "=height * 0.62", "=depth"]
    },
    {
      "bevel": 0.03,
      "bevel_segments": 2,
      "material": "body",
      "name": "lid",
      "position": [0, "=height * 0.81", 0],
      "shape": "box",
      "size": ["=width + 0.02", "=height * 0.38", "=depth + 0.02"]
    },
    {
      "array": {
        "count": 2,
        "position": ["=width * 0.6", 0, 0]
      },
      "material": "trim",
      "name": "straps",
      "position": ["=-width * 0.3", "=height * 0.31 - 0.015", 0],
      "shape": "box",
      "size": [0.07, "=height * 0.62 - 0.03", "=depth + 0.03"]
    },
    {
      "array": {
        "count": 2,
        "position": ["=width * 0.6", 0, 0]
      },
      "material": "trim",
      "name": "lid_straps",
      "position": ["=-width * 0.3", "=height * 0.81", 0],
      "shape": "box",
      "size": [0.07, "=height * 0.38 + 0.01", "=depth + 0.04"]
    },
    {
      "material": "trim",
      "name": "lock",
      "position": [0, "=height * 0.62", "=depth / 2 + 0.005"],
      "shape": "box",
      "size": [0.08, 0.1, 0.02]
    },
    {
      "material": "body",
      "name": "collision-convcolonly",
      "position": [0, "=height / 2", 0],
      "shape": "box",
      "size": ["=width", "=height", "=depth"]
    }
  ],
  "points": [
    {
      "name": "top",
      "position": [0, "=height", 0]
    },
    {
      "name": "ground",
      "position": [0, 0, 0]
    }
  ],
  "prop": {
    "extras": {
      "collision_open-convcolonly": {
        "material": "body",
        "name": "collision_open-convcolonly",
        "position": [0, "=height * 0.31", 0],
        "shape": "box",
        "size": ["=width", "=height * 0.62", "=depth"]
      }
    },
    "group": "containers",
    "primary": "body",
    "ranges": {
      "depth": [0.4, 0.75],
      "height": [0.4, 0.8],
      "width": [0.6, 1.3]
    },
    "slots": {
      "body": "wood",
      "trim": "iron"
    },
    "words": {
      "no lid": {
        "add": ["collision_open-convcolonly"],
        "remove": ["lid", "lid_straps", "lock", "collision-convcolonly"]
      }
    }
  }
}
)json";

constexpr std::string_view kSack = R"json({
  "checks": {
    "max_triangles": 500
  },
  "format": 1,
  "materials": {
    "body": {
      "albedo_color": [0.72, 0.62, 0.45, 1.0],
      "roughness": 0.95
    },
    "tie": {
      "albedo_color": [0.72, 0.62, 0.45, 1.0],
      "roughness": 0.95
    }
  },
  "parameters": {
    "height": 0.6,
    "radius": 0.3
  },
  "parts": [
    {
      "material": "body",
      "name": "body",
      "position": [0, "=height / 2", 0],
      "radial_segments": 12,
      "radius": "=radius",
      "rings": 6,
      "scale": [1, "=height / (radius * 2)", 1],
      "shape": "sphere"
    },
    {
      "height": "=height * 0.2",
      "material": "body",
      "name": "neck",
      "position": [0, "=height * 0.9", 0],
      "radius": "=radius * 0.3",
      "shape": "cylinder",
      "sides": 8
    },
    {
      "material": "body",
      "name": "tuft",
      "position": [0, "=height * 0.99", 0],
      "radial_segments": 8,
      "radius": "=radius * 0.4",
      "rings": 4,
      "scale": [1, 0.6, 1],
      "shape": "sphere"
    },
    {
      "inner_radius": "=radius * 0.28",
      "material": "tie",
      "name": "tie",
      "outer_radius": "=radius * 0.28 + 0.03",
      "position": [0, "=height * 0.86", 0],
      "ring_sides": 4,
      "shape": "torus",
      "sides": 8
    },
    {
      "height": "=height * 0.99 + radius * 0.24",
      "material": "body",
      "name": "collision-convcolonly",
      "position": [0, "=(height * 0.99 + radius * 0.24) / 2", 0],
      "radius": "=radius",
      "shape": "cylinder",
      "sides": 10
    }
  ],
  "points": [
    {
      "name": "top",
      "position": [0, "=height * 1.05", 0]
    },
    {
      "name": "ground",
      "position": [0, 0, 0]
    }
  ],
  "prop": {
    "group": "containers",
    "primary": "body",
    "ranges": {
      "height": [0.4, 0.85],
      "radius": [0.22, 0.42]
    },
    "slots": {
      "body": "cloth",
      "tie": "cloth"
    },
    "words": {
      "full": {
        "lean": {
          "height": 1
        }
      },
      "slumped": {
        "lean": {
          "height": 0,
          "radius": 1
        }
      }
    }
  }
}
)json";

constexpr std::string_view kPot = R"json({
  "checks": {
    "max_triangles": 700
  },
  "format": 1,
  "materials": {
    "body": {
      "albedo_color": [0.5, 0.5, 0.52, 1.0],
      "roughness": 0.9
    },
    "lid": {
      "albedo_color": [0.5, 0.5, 0.52, 1.0],
      "roughness": 0.9
    }
  },
  "parameters": {
    "height": 0.45,
    "radius": 0.3,
    "wall": 0.02
  },
  "parts": [
    {
      "material": "body",
      "mode": "spin",
      "name": "body",
      "polygon": [
        [0, 0],
        ["=radius * 0.55", 0],
        ["=radius * 0.9", "=height * 0.2"],
        ["=radius", "=height * 0.5"],
        ["=radius * 0.8", "=height * 0.9"],
        ["=radius * 0.85", "=height"],
        ["=radius * 0.85 - wall", "=height"],
        ["=radius * 0.8 - wall", "=height * 0.9"],
        ["=radius - wall", "=height * 0.5"],
        ["=radius * 0.9 - wall", "=height * 0.2"],
        ["=radius * 0.5", "=wall"],
        [0, "=wall"]
      ],
      "shape": "polygon",
      "spin_sides": 14
    },
    {
      "children": [
        {
          "height": 0.03,
          "material": "lid",
          "name": "plate",
          "position": [0, "=height + 0.015", 0],
          "radius": "=radius * 0.85 + 0.01",
          "shape": "cylinder",
          "sides": 14
        },
        {
          "material": "lid",
          "name": "knob",
          "position": [0, "=height + 0.05", 0],
          "radial_segments": 8,
          "radius": 0.04,
          "rings": 4,
          "shape": "sphere"
        }
      ],
      "material": "lid",
      "name": "lid",
      "shape": "combiner"
    },
    {
      "height": "=height + 0.07",
      "material": "body",
      "name": "collision-convcolonly",
      "position": [0, "=height / 2 + 0.035", 0],
      "radius": "=radius",
      "shape": "cylinder",
      "sides": 12
    }
  ],
  "points": [
    {
      "name": "top",
      "position": [0, "=height + 0.09", 0]
    },
    {
      "name": "ground",
      "position": [0, 0, 0]
    }
  ],
  "prop": {
    "extras": {
      "collision_open-convcolonly": {
        "height": "=height",
        "material": "body",
        "name": "collision_open-convcolonly",
        "position": [0, "=height / 2", 0],
        "radius": "=radius",
        "shape": "cylinder",
        "sides": 12
      }
    },
    "group": "containers",
    "primary": "body",
    "ranges": {
      "height": [0.3, 0.7],
      "radius": [0.2, 0.5]
    },
    "slots": {
      "body": "stone",
      "lid": "stone"
    },
    "words": {
      "no lid": {
        "add": ["collision_open-convcolonly"],
        "remove": ["lid", "collision-convcolonly"]
      }
    }
  }
}
)json";

constexpr std::string_view kTable = R"json({
  "checks": {
    "max_triangles": 600
  },
  "format": 1,
  "materials": {
    "legs": {
      "albedo_color": [0.55, 0.38, 0.22, 1.0],
      "roughness": 0.8
    },
    "top": {
      "albedo_color": [0.55, 0.38, 0.22, 1.0],
      "roughness": 0.8
    }
  },
  "parameters": {
    "depth": 0.8,
    "height": 0.75,
    "leg": 0.07,
    "thickness": 0.05,
    "width": 1.2
  },
  "parts": [
    {
      "bevel": 0.01,
      "bevel_segments": 1,
      "material": "top",
      "name": "tabletop",
      "position": [0, "=height - thickness / 2", 0],
      "shape": "box",
      "size": ["=width", "=thickness", "=depth"]
    },
    {
      "children": [
        {
          "array": {
            "count": 2,
            "position": [0, 0, "=depth - leg * 2"]
          },
          "children": [
            {
              "array": {
                "count": 2,
                "position": ["=width - leg * 2", 0, 0]
              },
              "height": "=height - thickness",
              "material": "legs",
              "name": "leg",
              "position": ["=-width / 2 + leg", "=(height - thickness) / 2", 0],
              "radius": "=leg / 2",
              "shape": "cylinder",
              "sides": 8
            }
          ],
          "position": [0, 0, "=-depth / 2 + leg"],
          "shape": "combiner"
        }
      ],
      "material": "legs",
      "name": "legs",
      "shape": "combiner"
    },
    {
      "material": "top",
      "name": "collision-convcolonly",
      "position": [0, "=height / 2", 0],
      "shape": "box",
      "size": ["=width", "=height", "=depth"]
    }
  ],
  "points": [
    {
      "name": "top",
      "position": [0, "=height", 0]
    },
    {
      "name": "ground",
      "position": [0, 0, 0]
    }
  ],
  "prop": {
    "extras": {
      "round_top": {
        "height": "=thickness",
        "material": "top",
        "name": "round_top",
        "position": [0, "=height - thickness / 2", 0],
        "radius": "=width / 2",
        "scale": [1, 1, "=depth / width"],
        "shape": "cylinder",
        "sides": 24
      }
    },
    "group": "furniture",
    "primary": "top",
    "ranges": {
      "depth": [0.7, 1.8],
      "height": [0.6, 0.9],
      "width": [0.7, 1.8]
    },
    "slots": {
      "legs": "wood",
      "top": "wood"
    },
    "words": {
      "round": {
        "add": ["round_top"],
        "lean": {
          "depth": 0.5,
          "width": 0.5
        },
        "remove": ["tabletop"]
      }
    }
  }
}
)json";

constexpr std::string_view kChair = R"json({
  "checks": {
    "max_triangles": 700
  },
  "format": 1,
  "materials": {
    "body": {
      "albedo_color": [0.55, 0.38, 0.22, 1.0],
      "roughness": 0.8
    },
    "cushion": {
      "albedo_color": [0.72, 0.62, 0.45, 1.0],
      "roughness": 0.95
    }
  },
  "parameters": {
    "depth": 0.45,
    "height": 0.9,
    "leg": 0.04,
    "seat": 0.45,
    "width": 0.45
  },
  "parts": [
    {
      "bevel": 0.008,
      "bevel_segments": 1,
      "material": "body",
      "name": "seat",
      "position": [0, "=seat - 0.025", 0],
      "shape": "box",
      "size": ["=width", 0.05, "=depth"]
    },
    {
      "bevel": 0.015,
      "bevel_segments": 1,
      "material": "cushion",
      "name": "cushion",
      "position": [0, "=seat + 0.02", 0],
      "shape": "box",
      "size": ["=width - 0.04", 0.04, "=depth - 0.04"]
    },
    {
      "children": [
        {
          "array": {
            "count": 2,
            "position": [0, 0, "=depth - leg * 2"]
          },
          "children": [
            {
              "array": {
                "count": 2,
                "position": ["=width - leg * 2", 0, 0]
              },
              "height": "=seat - 0.05",
              "material": "body",
              "name": "leg",
              "position": ["=-width / 2 + leg", "=(seat - 0.05) / 2", 0],
              "radius": "=leg / 2",
              "shape": "cylinder",
              "sides": 8
            }
          ],
          "position": [0, 0, "=-depth / 2 + leg"],
          "shape": "combiner"
        }
      ],
      "material": "body",
      "name": "legs",
      "shape": "combiner"
    },
    {
      "array": {
        "count": 2,
        "position": ["=width - leg", 0, 0]
      },
      "material": "body",
      "name": "back_posts",
      "position": ["=-width / 2 + leg / 2", "=seat + (height - seat) / 2", "=-depth / 2 + leg / 2"],
      "shape": "box",
      "size": ["=leg", "=height - seat", "=leg"]
    },
    {
      "material": "body",
      "name": "back_rail",
      "position": [0, "=height - 0.04", "=-depth / 2 + leg / 2"],
      "shape": "box",
      "size": ["=width", 0.08, "=leg"]
    },
    {
      "material": "body",
      "name": "back_slat",
      "position": [0, "=seat + (height - seat) * 0.5", "=-depth / 2 + leg / 2"],
      "shape": "box",
      "size": ["=width - leg * 2", "=(height - seat) * 0.3", 0.02]
    },
    {
      "material": "body",
      "name": "collision-convcolonly",
      "position": [0, "=height / 2", 0],
      "shape": "box",
      "size": ["=width", "=height", "=depth"]
    }
  ],
  "points": [
    {
      "name": "top",
      "position": [0, "=height", 0]
    },
    {
      "name": "ground",
      "position": [0, 0, 0]
    }
  ],
  "prop": {
    "extras": {
      "arm_posts": {
        "array": {
          "count": 2,
          "position": ["=width - 0.05", 0, 0]
        },
        "height": "=min(seat + 0.2, height - 0.04) - 0.02 - seat",
        "material": "body",
        "name": "arm_posts",
        "position": ["=-width / 2 + 0.025", "=seat + (min(seat + 0.2, height - 0.04) - 0.02 - seat) / 2", "=depth * 0.3"],
        "radius": 0.015,
        "shape": "cylinder",
        "sides": 6
      },
      "armrests": {
        "array": {
          "count": 2,
          "position": ["=width - 0.05", 0, 0]
        },
        "material": "body",
        "name": "armrests",
        "position": ["=-width / 2 + 0.025", "=min(seat + 0.2, height - 0.04)", 0.02],
        "shape": "box",
        "size": [0.05, 0.04, "=depth * 0.8"]
      }
    },
    "group": "furniture",
    "primary": "body",
    "ranges": {
      "depth": [0.38, 0.6],
      "height": [0.7, 1.2],
      "seat": [0.38, 0.55],
      "width": [0.38, 0.6]
    },
    "slots": {
      "body": "wood",
      "cushion": "cloth"
    },
    "words": {
      "armrests": {
        "add": ["armrests", "arm_posts"]
      }
    }
  }
}
)json";

constexpr std::string_view kStool = R"json({
  "checks": {
    "max_triangles": 500
  },
  "format": 1,
  "materials": {
    "cushion": {
      "albedo_color": [0.72, 0.62, 0.45, 1.0],
      "roughness": 0.95
    },
    "seat": {
      "albedo_color": [0.55, 0.38, 0.22, 1.0],
      "roughness": 0.8
    }
  },
  "parameters": {
    "height": 0.45,
    "radius": 0.2
  },
  "parts": [
    {
      "bevel": 0.008,
      "bevel_segments": 1,
      "height": 0.05,
      "material": "seat",
      "name": "seat",
      "position": [0, "=height - 0.025", 0],
      "radius": "=radius",
      "shape": "cylinder",
      "sides": 16
    },
    {
      "array": {
        "count": 3,
        "rotation": [0, 2.0943951, 0]
      },
      "height": "=height - 0.05",
      "material": "seat",
      "name": "legs",
      "position": ["=radius * 0.6", "=(height - 0.05) / 2", 0],
      "radius": 0.02,
      "shape": "cylinder",
      "sides": 8
    },
    {
      "height": "=height",
      "material": "seat",
      "name": "collision-convcolonly",
      "position": [0, "=height / 2", 0],
      "radius": "=radius",
      "shape": "cylinder",
      "sides": 12
    }
  ],
  "points": [
    {
      "name": "top",
      "position": [0, "=height", 0]
    },
    {
      "name": "ground",
      "position": [0, 0, 0]
    }
  ],
  "prop": {
    "extras": {
      "collision_padded-convcolonly": {
        "height": "=height + 0.06",
        "material": "seat",
        "name": "collision_padded-convcolonly",
        "position": [0, "=(height + 0.06) / 2", 0],
        "radius": "=radius",
        "shape": "cylinder",
        "sides": 12
      },
      "cushion": {
        "height": 0.06,
        "material": "cushion",
        "name": "cushion",
        "position": [0, "=height + 0.03", 0],
        "radius": "=radius * 0.95",
        "shape": "cylinder",
        "sides": 16
      }
    },
    "group": "furniture",
    "primary": "seat",
    "ranges": {
      "height": [0.3, 0.75],
      "radius": [0.15, 0.3]
    },
    "slots": {
      "cushion": "cloth",
      "seat": "wood"
    },
    "words": {
      "padded": {
        "add": ["cushion", "collision_padded-convcolonly"],
        "remove": ["collision-convcolonly"]
      }
    }
  }
}
)json";

constexpr std::string_view kShelf = R"json({
  "checks": {
    "max_triangles": 700
  },
  "format": 1,
  "materials": {
    "body": {
      "albedo_color": [0.55, 0.38, 0.22, 1.0],
      "roughness": 0.8
    }
  },
  "parameters": {
    "board": 0.03,
    "depth": 0.3,
    "height": 1.6,
    "shelves": 3,
    "side": 0.04,
    "width": 1.0
  },
  "parts": [
    {
      "array": {
        "count": 2,
        "position": ["=width - side", 0, 0]
      },
      "material": "body",
      "name": "sides",
      "position": ["=-width / 2 + side / 2", "=height / 2", 0],
      "shape": "box",
      "size": ["=side", "=height", "=depth"]
    },
    {
      "array": {
        "count": "=shelves + 1",
        "position": [0, "=(height - board) / shelves", 0]
      },
      "material": "body",
      "name": "boards",
      "position": [0, "=board / 2", 0.01],
      "shape": "box",
      "size": ["=width - side * 2", "=board", "=depth - 0.02"]
    },
    {
      "material": "body",
      "name": "back",
      "position": [0, "=height / 2", "=-depth / 2 + 0.0075"],
      "shape": "box",
      "size": ["=width", "=height", 0.015]
    },
    {
      "material": "body",
      "name": "collision-convcolonly",
      "position": [0, "=height / 2", 0],
      "shape": "box",
      "size": ["=width", "=height", "=depth"]
    }
  ],
  "points": [
    {
      "name": "top",
      "position": [0, "=height", 0]
    },
    {
      "name": "ground",
      "position": [0, 0, 0]
    }
  ],
  "prop": {
    "group": "furniture",
    "primary": "body",
    "ranges": {
      "depth": [0.2, 0.5],
      "height": [1.0, 2.2],
      "shelves": [1, 6],
      "width": [0.6, 1.6]
    },
    "slots": {
      "body": "wood"
    },
    "words": {
      "shelves": {
        "count": "shelves"
      }
    }
  }
}
)json";

constexpr std::string_view kBed = R"json({
  "checks": {
    "max_triangles": 700
  },
  "format": 1,
  "materials": {
    "bedding": {
      "albedo_color": [0.72, 0.62, 0.45, 1.0],
      "roughness": 0.95
    },
    "frame": {
      "albedo_color": [0.55, 0.38, 0.22, 1.0],
      "roughness": 0.8
    }
  },
  "parameters": {
    "height": 0.9,
    "length": 2.0,
    "width": 1.0
  },
  "parts": [
    {
      "array": {
        "count": 2,
        "position": ["=width - 0.08", 0, 0]
      },
      "material": "frame",
      "name": "legs",
      "position": ["=-width / 2 + 0.04", 0.1, "=-length / 2 + 0.04"],
      "shape": "box",
      "size": [0.08, 0.2, 0.08]
    },
    {
      "array": {
        "count": 2,
        "position": ["=width - 0.08", 0, 0]
      },
      "material": "frame",
      "name": "legs_front",
      "position": ["=-width / 2 + 0.04", 0.1, "=length / 2 - 0.04"],
      "shape": "box",
      "size": [0.08, 0.2, 0.08]
    },
    {
      "bevel": 0.01,
      "bevel_segments": 1,
      "material": "frame",
      "name": "frame",
      "position": [0, 0.26, 0],
      "shape": "box",
      "size": ["=width", 0.12, "=length"]
    },
    {
      "bevel": 0.03,
      "bevel_segments": 1,
      "material": "bedding",
      "name": "mattress",
      "position": [0, 0.42, 0.03],
      "shape": "box",
      "size": ["=width - 0.06", 0.2, "=length - 0.1"]
    },
    {
      "material": "frame",
      "name": "headboard",
      "position": [0, "=0.32 + (height - 0.32) / 2", "=-length / 2 + 0.03"],
      "shape": "box",
      "size": ["=width", "=height - 0.32", 0.06]
    },
    {
      "bevel": 0.04,
      "bevel_segments": 1,
      "material": "bedding",
      "name": "pillow",
      "position": [0, 0.57, "=-length / 2 + 0.35"],
      "shape": "box",
      "size": ["=width * 0.6", 0.1, 0.4]
    },
    {
      "material": "frame",
      "name": "collision-convcolonly",
      "position": [0, "=height / 2", 0],
      "shape": "box",
      "size": ["=width", "=height", "=length"]
    }
  ],
  "points": [
    {
      "name": "top",
      "position": [0, 0.52, 0]
    },
    {
      "name": "ground",
      "position": [0, 0, 0]
    }
  ],
  "prop": {
    "extras": {
      "footboard": {
        "material": "frame",
        "name": "footboard",
        "position": [0, 0.495, "=length / 2 - 0.03"],
        "shape": "box",
        "size": ["=width", 0.35, 0.06]
      }
    },
    "group": "furniture",
    "primary": "frame",
    "ranges": {
      "height": [0.7, 1.3],
      "length": [1.8, 2.2],
      "width": [0.8, 1.8]
    },
    "slots": {
      "bedding": "cloth",
      "frame": "wood"
    },
    "words": {
      "footboard": {
        "add": ["footboard"]
      }
    }
  }
}
)json";

constexpr std::string_view kLampPost = R"json({
  "checks": {
    "max_triangles": 500
  },
  "format": 1,
  "materials": {
    "lamp": {
      "albedo_color": [0.72, 0.62, 0.45, 1.0],
      "roughness": 0.95
    },
    "post": {
      "albedo_color": [0.2, 0.2, 0.22, 1.0],
      "metallic": 1.0,
      "roughness": 0.45
    }
  },
  "parameters": {
    "height": 3.0,
    "radius": 0.05
  },
  "parts": [
    {
      "height": 0.3,
      "material": "post",
      "name": "base",
      "position": [0, 0.15, 0],
      "radius": "=radius * 2.6",
      "shape": "cylinder",
      "sides": 12
    },
    {
      "height": "=height - 0.1",
      "material": "post",
      "name": "pole",
      "position": [0, "=(height - 0.1) / 2", 0],
      "radius": "=radius",
      "shape": "cylinder",
      "sides": 10
    },
    {
      "height": 0.3,
      "material": "lamp",
      "name": "lamp",
      "position": [0, "=height - 0.05", 0],
      "radius": 0.1,
      "shape": "cylinder",
      "sides": 8
    },
    {
      "cone": true,
      "height": 0.14,
      "material": "post",
      "name": "cap",
      "position": [0, "=height + 0.17", 0],
      "radius": 0.16,
      "shape": "cylinder",
      "sides": 8
    },
    {
      "material": "post",
      "name": "finial",
      "position": [0, "=height + 0.26", 0],
      "radial_segments": 6,
      "radius": 0.03,
      "rings": 3,
      "shape": "sphere"
    },
    {
      "height": "=height + 0.3",
      "material": "post",
      "name": "collision-convcolonly",
      "position": [0, "=height / 2 + 0.15", 0],
      "radius": "=max(radius * 2.6, 0.16)",
      "shape": "cylinder",
      "sides": 8
    }
  ],
  "points": [
    {
      "name": "top",
      "position": [0, "=height + 0.3", 0]
    },
    {
      "name": "ground",
      "position": [0, 0, 0]
    },
    {
      "name": "light",
      "position": [0, "=height - 0.05", 0]
    }
  ],
  "prop": {
    "extras": {
      "arm": {
        "material": "post",
        "name": "arm",
        "position": [0, "=height - 0.25", 0],
        "shape": "box",
        "size": [0.7, 0.04, 0.04]
      },
      "collision_arm-convcolonly": {
        "material": "post",
        "name": "collision_arm-convcolonly",
        "position": [0, "=height - 0.2975", 0],
        "shape": "box",
        "size": [0.94, 0.355, 0.24]
      },
      "side_caps": {
        "array": {
          "count": 2,
          "position": [0.7, 0, 0]
        },
        "cone": true,
        "height": 0.1,
        "material": "post",
        "name": "side_caps",
        "position": ["=-0.35", "=height - 0.17", 0],
        "radius": 0.12,
        "shape": "cylinder",
        "sides": 8
      },
      "side_lamps": {
        "array": {
          "count": 2,
          "position": [0.7, 0, 0]
        },
        "height": 0.25,
        "material": "lamp",
        "name": "side_lamps",
        "position": ["=-0.35", "=height - 0.35", 0],
        "radius": 0.08,
        "shape": "cylinder",
        "sides": 8
      }
    },
    "group": "fixtures",
    "primary": "post",
    "ranges": {
      "height": [2.2, 4.5],
      "radius": [0.04, 0.09]
    },
    "slots": {
      "lamp": "cloth",
      "post": "iron"
    },
    "words": {
      "double": {
        "add": ["arm", "side_lamps", "side_caps", "collision_arm-convcolonly"]
      }
    }
  }
}
)json";

constexpr std::string_view kLantern = R"json({
  "checks": {
    "max_triangles": 500
  },
  "format": 1,
  "materials": {
    "frame": {
      "albedo_color": [0.2, 0.2, 0.22, 1.0],
      "metallic": 1.0,
      "roughness": 0.45
    },
    "shade": {
      "albedo_color": [0.72, 0.62, 0.45, 1.0],
      "roughness": 0.95
    }
  },
  "parameters": {
    "height": 0.25,
    "radius": 0.07
  },
  "parts": [
    {
      "height": 0.03,
      "material": "frame",
      "name": "base",
      "position": [0, 0.015, 0],
      "radius": "=radius * 1.1",
      "shape": "cylinder",
      "sides": 10
    },
    {
      "height": "=height * 0.7",
      "material": "shade",
      "name": "shade",
      "position": [0, "=0.03 + height * 0.35", 0],
      "radius": "=radius",
      "shape": "cylinder",
      "sides": 10
    },
    {
      "array": {
        "count": 4,
        "rotation": [0, 1.5707963, 0]
      },
      "height": "=height * 0.7",
      "material": "frame",
      "name": "bars",
      "position": ["=radius", "=0.03 + height * 0.35", 0],
      "radius": 0.006,
      "shape": "cylinder",
      "sides": 4
    },
    {
      "cone": true,
      "height": 0.06,
      "material": "frame",
      "name": "cap",
      "position": [0, "=0.03 + height * 0.7 + 0.03", 0],
      "radius": "=radius * 1.3",
      "shape": "cylinder",
      "sides": 10
    },
    {
      "inner_radius": 0.04,
      "material": "frame",
      "name": "handle",
      "outer_radius": 0.05,
      "position": [0, "=0.03 + height * 0.7 + 0.1", 0],
      "ring_sides": 4,
      "rotation": [1.5707963, 0, 0],
      "shape": "torus",
      "sides": 10
    },
    {
      "height": "=height * 0.7 + 0.18",
      "material": "frame",
      "name": "collision-convcolonly",
      "position": [0, "=(height * 0.7 + 0.18) / 2", 0],
      "radius": "=radius * 1.3",
      "shape": "cylinder",
      "sides": 8
    }
  ],
  "points": [
    {
      "name": "top",
      "position": [0, "=height + 0.15", 0]
    },
    {
      "name": "ground",
      "position": [0, 0, 0]
    },
    {
      "name": "hang",
      "position": [0, "=height + 0.14", 0]
    }
  ],
  "prop": {
    "extras": {
      "collision_bare-convcolonly": {
        "height": "=height * 0.7 + 0.09",
        "material": "frame",
        "name": "collision_bare-convcolonly",
        "position": [0, "=(height * 0.7 + 0.09) / 2", 0],
        "radius": "=radius * 1.3",
        "shape": "cylinder",
        "sides": 10
      }
    },
    "group": "fixtures",
    "primary": "frame",
    "ranges": {
      "height": [0.18, 0.4],
      "radius": [0.05, 0.11]
    },
    "slots": {
      "frame": "iron",
      "shade": "cloth"
    },
    "words": {
      "no handle": {
        "add": ["collision_bare-convcolonly"],
        "remove": ["handle", "collision-convcolonly"]
      }
    }
  }
}
)json";

constexpr std::string_view kSign = R"json({
  "checks": {
    "max_triangles": 400
  },
  "format": 1,
  "materials": {
    "board": {
      "albedo_color": [0.55, 0.38, 0.22, 1.0],
      "roughness": 0.8
    },
    "metal": {
      "albedo_color": [0.2, 0.2, 0.22, 1.0],
      "metallic": 1.0,
      "roughness": 0.45
    },
    "post": {
      "albedo_color": [0.55, 0.38, 0.22, 1.0],
      "roughness": 0.8
    }
  },
  "parameters": {
    "height": 1.8,
    "width": 0.8
  },
  "parts": [
    {
      "material": "post",
      "name": "post",
      "position": [0, "=height / 2", -0.025],
      "shape": "box",
      "size": [0.1, "=height", 0.1]
    },
    {
      "bevel": 0.01,
      "bevel_segments": 1,
      "material": "board",
      "name": "board",
      "position": [0, "=height - 0.4", 0.05],
      "shape": "box",
      "size": ["=width", 0.45, 0.05]
    },
    {
      "material": "post",
      "name": "collision-convcolonly",
      "position": [0, "=height / 2", 0],
      "shape": "box",
      "size": ["=width", "=height", 0.15]
    }
  ],
  "points": [
    {
      "name": "top",
      "position": [0, "=height", 0]
    },
    {
      "name": "ground",
      "position": [0, 0, 0]
    }
  ],
  "prop": {
    "extras": {
      "arm": {
        "material": "metal",
        "name": "arm",
        "position": ["=(width + 0.15) / 2", "=height - 0.1", -0.025],
        "shape": "box",
        "size": ["=width + 0.15", 0.04, 0.04]
      },
      "chains": {
        "array": {
          "count": 2,
          "position": ["=width - 0.2", 0, 0]
        },
        "height": 0.06,
        "material": "metal",
        "name": "chains",
        "position": ["=0.2", "=height - 0.145", -0.025],
        "radius": 0.008,
        "shape": "cylinder",
        "sides": 4
      },
      "collision_board-convcolonly": {
        "material": "board",
        "name": "collision_board-convcolonly",
        "position": ["=(width + 0.2) / 2", "=height - 0.3525", -0.025],
        "shape": "box",
        "size": ["=width + 0.1", 0.545, 0.05]
      },
      "collision_post-convcolonly": {
        "material": "post",
        "name": "collision_post-convcolonly",
        "position": [0, "=height / 2", -0.025],
        "shape": "box",
        "size": [0.1, "=height", 0.1]
      },
      "hanging_board": {
        "bevel": 0.01,
        "bevel_segments": 1,
        "material": "board",
        "name": "hanging_board",
        "position": ["=0.1 + width / 2", "=height - 0.4", -0.025],
        "shape": "box",
        "size": ["=width", 0.45, 0.05]
      }
    },
    "group": "fixtures",
    "primary": "board",
    "ranges": {
      "height": [1.2, 2.4],
      "width": [0.5, 1.4]
    },
    "slots": {
      "board": "wood",
      "metal": "iron",
      "post": "wood"
    },
    "words": {
      "hanging": {
        "add": ["arm", "hanging_board", "chains", "collision_post-convcolonly", "collision_board-convcolonly"],
        "remove": ["board", "collision-convcolonly"]
      }
    }
  }
}
)json";

constexpr std::string_view kFenceSegment = R"json({
  "checks": {
    "max_triangles": 700
  },
  "format": 1,
  "materials": {
    "body": {
      "albedo_color": [0.55, 0.38, 0.22, 1.0],
      "roughness": 0.8
    }
  },
  "parameters": {
    "height": 1.0,
    "length": 2.0,
    "pickets": 8,
    "post": 0.1
  },
  "parts": [
    {
      "array": {
        "count": 2,
        "position": ["=length - post", 0, 0]
      },
      "material": "body",
      "name": "posts",
      "position": ["=-length / 2 + post / 2", "=(height + 0.05) / 2", 0],
      "shape": "box",
      "size": ["=post", "=height + 0.05", "=post"]
    },
    {
      "array": {
        "count": 2,
        "position": [0, "=height * 0.45", 0]
      },
      "material": "body",
      "name": "rails",
      "position": [0, "=height * 0.3", "=-0.03"],
      "shape": "box",
      "size": ["=length - post * 2", 0.06, 0.04]
    },
    {
      "array": {
        "count": "=pickets",
        "position": ["=(length - post * 2) / pickets", 0, 0]
      },
      "material": "body",
      "name": "pickets",
      "position": ["=-length / 2 + post + (length - post * 2) / pickets / 2", "=height * 0.45", 0.01],
      "shape": "box",
      "size": [0.08, "=height * 0.9", 0.02]
    },
    {
      "material": "body",
      "name": "collision-convcolonly",
      "position": [0, "=(height + 0.05) / 2", 0],
      "shape": "box",
      "size": ["=length", "=height + 0.05", "=post"]
    }
  ],
  "points": [
    {
      "name": "top",
      "position": [0, "=height", 0]
    },
    {
      "name": "ground",
      "position": [0, 0, 0]
    }
  ],
  "prop": {
    "group": "fixtures",
    "primary": "body",
    "ranges": {
      "height": [0.7, 1.5],
      "length": [1.2, 3.0],
      "pickets": [4, 16]
    },
    "slots": {
      "body": "wood"
    },
    "words": {
      "pickets": {
        "count": "pickets"
      }
    }
  }
}
)json";

constexpr std::string_view kRock = R"json({
  "checks": {
    "max_triangles": 600
  },
  "format": 1,
  "materials": {
    "body": {
      "albedo_color": [0.5, 0.5, 0.52, 1.0],
      "roughness": 0.9
    }
  },
  "parameters": {
    "height": 0.4,
    "radius": 0.5
  },
  "parts": [
    {
      "bevel": "=height * 0.25",
      "bevel_segments": 1,
      "height": "=height",
      "material": "body",
      "name": "body",
      "position": [0, "=height / 2", 0],
      "radius": "=radius",
      "shape": "cylinder",
      "sides": 8
    },
    {
      "bevel": "=min(height * 0.15, radius * 0.45)",
      "bevel_segments": 1,
      "height": "=height * 0.7",
      "material": "body",
      "name": "lump",
      "position": ["=radius * 0.6", "=height * 0.35", "=radius * 0.3"],
      "radius": "=radius * 0.5",
      "rotation": [0, 0.5, 0],
      "shape": "cylinder",
      "sides": 6
    },
    {
      "bevel": "=min(height * 0.15, radius * 0.45)",
      "bevel_segments": 1,
      "height": "=height * 0.6",
      "material": "body",
      "name": "lump_back",
      "position": ["=-radius * 0.6", "=height * 0.3", "=-radius * 0.3"],
      "radius": "=radius * 0.5",
      "rotation": [0, 0.5, 0],
      "shape": "cylinder",
      "sides": 6
    },
    {
      "height": "=height",
      "material": "body",
      "name": "collision-convcolonly",
      "position": [0, "=height / 2", 0],
      "radius": "=radius",
      "shape": "cylinder",
      "sides": 8
    }
  ],
  "points": [
    {
      "name": "top",
      "position": [0, "=height", 0]
    },
    {
      "name": "ground",
      "position": [0, 0, 0]
    }
  ],
  "prop": {
    "group": "nature",
    "primary": "body",
    "ranges": {
      "height": [0.2, 1.0],
      "radius": [0.25, 1.2]
    },
    "slots": {
      "body": "stone"
    },
    "words": {
      "boulder": {
        "lean": {
          "height": 1,
          "radius": 1
        }
      },
      "flat": {
        "lean": {
          "height": 0
        }
      }
    }
  }
}
)json";

constexpr std::string_view kStump = R"json({
  "checks": {
    "max_triangles": 500
  },
  "format": 1,
  "materials": {
    "bark": {
      "albedo_color": [0.55, 0.38, 0.22, 1.0],
      "roughness": 0.8
    },
    "rings": {
      "albedo_color": [0.76, 0.6, 0.38, 1.0],
      "roughness": 0.8
    }
  },
  "parameters": {
    "height": 0.4,
    "radius": 0.3
  },
  "parts": [
    {
      "material": "bark",
      "mode": "spin",
      "name": "bark",
      "polygon": [
        [0, 0],
        ["=radius * 1.3", 0],
        ["=radius * 1.1", "=height * 0.2"],
        ["=radius", "=height * 0.5"],
        ["=radius * 0.95", "=height"],
        [0, "=height"]
      ],
      "shape": "polygon",
      "spin_sides": 12
    },
    {
      "height": 0.01,
      "material": "rings",
      "name": "cut",
      "position": [0, "=height + 0.005", 0],
      "radius": "=radius * 0.93",
      "shape": "cylinder",
      "sides": 12
    },
    {
      "height": "=height",
      "material": "bark",
      "name": "collision-convcolonly",
      "position": [0, "=height / 2", 0],
      "radius": "=radius * 1.25",
      "shape": "cylinder",
      "sides": 12
    }
  ],
  "points": [
    {
      "name": "top",
      "position": [0, "=height + 0.01", 0]
    },
    {
      "name": "ground",
      "position": [0, 0, 0]
    }
  ],
  "prop": {
    "extras": {
      "collision_rooted-convcolonly": {
        "height": "=height",
        "material": "bark",
        "name": "collision_rooted-convcolonly",
        "position": [0, "=height / 2", 0],
        "radius": "=radius * 1.4",
        "shape": "cylinder",
        "sides": 12
      },
      "roots": {
        "array": {
          "count": 3,
          "rotation": [0, 2.0943951, 0]
        },
        "material": "bark",
        "name": "roots",
        "position": ["=radius * 1.1", "=radius * 0.07 + 0.04", 0],
        "rotation": [0, 0, -0.2],
        "shape": "box",
        "size": ["=radius * 0.7", 0.07, 0.1]
      }
    },
    "group": "nature",
    "primary": "bark",
    "ranges": {
      "height": [0.2, 0.9],
      "radius": [0.2, 0.6]
    },
    "slots": {
      "bark": "wood",
      "rings": "pine"
    },
    "words": {
      "roots": {
        "add": ["roots", "collision_rooted-convcolonly"],
        "remove": ["collision-convcolonly"]
      }
    }
  }
}
)json";

constexpr std::array<PropKindText, 16> kKinds{{
    {"crate", kCrate},
    {"barrel", kBarrel},
    {"chest", kChest},
    {"sack", kSack},
    {"pot", kPot},
    {"table", kTable},
    {"chair", kChair},
    {"stool", kStool},
    {"shelf", kShelf},
    {"bed", kBed},
    {"lamp_post", kLampPost},
    {"lantern", kLantern},
    {"sign", kSign},
    {"fence_segment", kFenceSegment},
    {"rock", kRock},
    {"stump", kStump},
}};

} // namespace

std::span<const PropKindText> prop_kind_texts() {
    return kKinds;
}

} // namespace slash::scene3d::detail
