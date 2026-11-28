# Paddle Rally

Two paddles and a ball, made with nothing but gameplay code, a scene and tests.

- [src/rally.cpp](src/rally.cpp) registers three components and one system. `Paddle` is moved by
  its `up_action` and `down_action`, or by the computer when `computer` is set, which follows the
  ball at `skill` times the paddle's speed. `Ball` bounces off the top and bottom of the court and
  off the paddles, `speed_up` times faster each hit and angled by where it hits. `Rally` keeps the
  score, serves after each point toward the side that lost it, and writes the score, or the
  winner, to its entity's `Label`.
- [scenes/main.scene.json](scenes/main.scene.json) is the 640 by 360 court: the left paddle is
  the player's (W and S, or the left stick), the right one the computer's. Set the left one's
  `computer` to `true` to watch, or the right one's to `false` for two players (Up and Down).
- [tests/rally.test.json](tests/rally.test.json) plays it headless: the computer returns the
  serve, holding `left_up` moves the left paddle, the ball stays between the top and the bottom,
  and the computer wins 5 to 0 against a player who never moves.

```bash
slash-cli build                                   # compile src/ into .slash/gameplay/
slash-cli test                                    # {"failed":[],"passed":4,"tests":4}
slash-cli run --scene scenes/main.scene.json      # play it in a window
```

An agent changes the rules the same way: edit a field in the scene (`points_to_win`, `skill`,
`speed_up`), or the code, then `slash-cli build` and `slash-cli test` again.
