#pragma once

// A list as "camera.txt" in a guest's folder has it (readGuestCamera() in core/burst_camera.h), with made-up numbers.

#include <memory>
#include <sstream>
#include <string>
#include <string_view>

#include "core/burst_camera.h"

inline constexpr std::string_view kCameraList = R"(# a note
shots 4fc 145 1 120
  look 0 90 0.1 40
  tilt 0 10 0.1
  turn 0 60 0.1
  distance 0 400 0.1
shots 4fc 141 2 160
  look 0 90 0.1 40
  tilt 0 10 0.1
  turn 0 60 0.1
  distance 0 400 0.1
  turn 100 0 0.1
  distance 100 500 0.2
  follows_turn 110 0
  look 110 90 0.1 0
shots 4fc 142 3 200
  look 0 90 0.1 40
  tilt 0 10 0.1
  turn 0 60 0.1
  distance 0 400 0.1
  turn 100 0 0.1
  distance 100 500 0.2
  look 150 90 0.1 250
  follows_turn 110 0
  look 110 90 0.1 0
shots 5c8 169 1 100
  distance 0 300 0.1
shots 5c8 169 2 130
  distance 0 400 0.1
shots 5c8 169 3 100
  distance 0 500 0.1
  shake 50 10 8 20 2
shots 4fa 170 0 900
  look 0 90 0.1 80
  tilt 0 5 0.1
  turn 0 60 0.1
  distance 0 400 0.1
  stays 50
  look 50 90 1 0
  tilt 50 12 1
  turn 50 -40 1
  distance 50 1000 1
  tilt 51 0 400
  turn 51 120 400
  distance 51 700 400
shots 4fa 171 0 900
shots 4fa 172 0 900
shots 4fa 173 0 900
shots 4fa 174 0 900
  tilt 0 0 0.2
  turn 0 120 0.2
  distance 0 750 0.2
shots 4fa 175 0 900
  tilt 0 0 0.2
  turn 0 120 0.2
  distance 0 750 0.2
  follows 90
  look 90 90 0.1 -80
  tilt 90 -5 0.1
  turn 90 180 0.02
  distance 90 500 0.1
  as_high 130
  follows_turn 130 0
  stays 147
  look 147 200 0.1 150 100
  tilt 147 40 0.15
  turn 147 -120 0.1
  distance 147 900 0.1
scale 1.5
cut 50
cut_in 20 60
falls 130 200
low_holds 100 150
low_shot 150 170
holds 100
taps 5 3 1
parts 50 100 2 1 10 20
leg 170 50  -400 0 0  40 0 0  90
leg 170 58  -80 0 0  0 0 -20  90
leg 170 80  300 0 300  0 20 -10  180
leg 170 100  300 400 100  0 -20 0  -90
leg 170 120  300 0 100  0 0 0  -90
leg 171 0  -100 0 100  0 0 0  135
leg 172 0  100 0 100  0 0 0  -135
leg 173 0  100 0 -100  0 0 0  -45
leg 174 0  -400 0 0  60 0 0  90
leg 174 10  200 0 0  20 0 0  90
leg 174 20  400 0 0  0 0 0  90
leg 175 0  -400 0 0  60 0 0  90
leg 175 10  200 0 0  20 0 0  90
leg 175 20  400 0 0  0 0 0  90
leg 175 95  400 0 0  0 20 0  90  0 -0.5 0 0
leg 175 135  400 390 0  0 0 0  90  0 -0.5 0 -15
leg 175 147  400 351 0  5 4 0  -90  -0.2 -0.1 0 0
leg 175 172  460 418.5 0  0 1.5 0  -90
unknown 1 2 3
leg 176 1 2
  turn 5
)";

inline const std::shared_ptr<const tox2::GuestCamera> &cameraOfTheList() {
    static const auto camera = [] {
        std::istringstream file{std::string(kCameraList)};
        return std::make_shared<const tox2::GuestCamera>(tox2::readGuestCamera(file));
    }();
    return camera;
}

inline std::shared_ptr<const tox2::MotionShots> shotsOfTheList(std::uint32_t arte, std::uint32_t motion,
                                                               std::uint32_t level = 0) {
    const tox2::MotionShots *const shots = cameraOfTheList()->shotsOf(arte, motion, level);
    return shots != nullptr ? std::shared_ptr<const tox2::MotionShots>(cameraOfTheList(), shots) : nullptr;
}
