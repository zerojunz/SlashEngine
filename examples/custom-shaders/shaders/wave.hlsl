void vertex() {
    VERTEX.x += sin(TIME * speed) * amplitude * (1.0 - UV.y);
}

void fragment() {
    COLOR *= tint;
}
