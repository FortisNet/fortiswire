. /work/runs.sh
up burst1-block0 1 8 mix 2 0 300
tcp burst4-block0 4 1 3
up burst1-block0 1 1 1420 2 0 300
up burst4-block0 4 1 64 2 0 300
up burst1-block0 1 8 1420 2 0 300
up burst4-block0 4 8 1420 2 0 300
mem block0 0
tcp burst1-block0 1 1 3
up burst1-block0 1 1 mix 2 0 300
down burst4-block0 4 1 1420 2 300
down burst4-block0 4 1 64 2 300
up burst4-block0 4 8 64 2 0 300
down burst4-block0 4 8 64 2 300
mem block0 8
tcp burst4-block0 4 8 3
up paced-burst4-block0 4 1 1420 2 60000 300
up burst4-block0 4 1 mix 2 0 300
up burst1-block0 1 8 64 2 0 300
up burst4-block0 4 8 mix 2 0 300
mem block0 1
up burst1-block0 1 1 64 2 0 300
down burst4-block0 4 8 1420 2 300
up paced-burst1-block0 1 1 1420 2 60000 300
up burst4-block0 4 1 1420 2 0 300
tcp burst1-block0 1 8 3
mem block0 32
up burst1-block1 1 8 mix 2 0 300
mem block1 1
mem block1 0
up burst4-block1 4 8 64 2 0 300
up paced-burst1-block1 1 1 1420 2 60000 300
up burst1-block1 1 8 64 2 0 300
mem block1 8
up burst4-block1 4 1 mix 2 0 300
down burst4-block1 4 8 1420 2 300
down burst4-block1 4 1 1420 2 300
mem block1 32
tcp burst4-block1 4 1 3
down burst4-block1 4 8 64 2 300
up burst4-block1 4 1 1420 2 0 300
up burst4-block1 4 8 mix 2 0 300
up burst1-block1 1 1 mix 2 0 300
up burst4-block1 4 1 64 2 0 300
up burst4-block1 4 8 1420 2 0 300
tcp burst1-block1 1 8 3
tcp burst4-block1 4 8 3
up burst1-block1 1 1 64 2 0 300
up burst1-block1 1 1 1420 2 0 300
up burst1-block1 1 8 1420 2 0 300
up paced-burst4-block1 4 1 1420 2 60000 300
tcp burst1-block1 1 1 3
down burst4-block1 4 1 64 2 300
up burst4-block2 4 1 64 2 0 300
down burst4-block2 4 8 64 2 300
up burst4-block2 4 8 64 2 0 300
up burst1-block2 1 1 64 2 0 300
up paced-burst4-block2 4 1 1420 2 60000 300
up burst1-block2 1 1 mix 2 0 300
mem block2 32
down burst4-block2 4 1 64 2 300
up burst4-block2 4 8 1420 2 0 300
mem block2 1
tcp burst1-block2 1 8 3
up paced-burst1-block2 1 1 1420 2 60000 300
up burst1-block2 1 8 1420 2 0 300
up burst1-block2 1 1 1420 2 0 300
tcp burst4-block2 4 8 3
up burst4-block2 4 1 1420 2 0 300
mem block2 8
up burst4-block2 4 8 mix 2 0 300
down burst4-block2 4 1 1420 2 300
up burst4-block2 4 1 mix 2 0 300
up burst1-block2 1 8 64 2 0 300
down burst4-block2 4 8 1420 2 300
tcp burst4-block2 4 1 3
up burst1-block2 1 8 mix 2 0 300
tcp burst1-block2 1 1 3
mem block2 0
up burst1-block3 1 8 mix 2 0 300
up burst4-block3 4 8 mix 2 0 300
up paced-burst4-block3 4 1 1420 2 60000 300
down burst4-block3 4 1 64 2 300
tcp burst4-block3 4 1 3
up burst4-block3 4 1 mix 2 0 300
up burst1-block3 1 8 1420 2 0 300
tcp burst4-block3 4 8 3
up burst4-block3 4 1 64 2 0 300
up burst4-block3 4 8 1420 2 0 300
down burst4-block3 4 8 1420 2 300
down burst4-block3 4 1 1420 2 300
up burst4-block3 4 8 64 2 0 300
up burst1-block3 1 8 64 2 0 300
up burst1-block3 1 1 mix 2 0 300
up burst4-block3 4 1 1420 2 0 300
tcp burst1-block3 1 1 3
tcp burst1-block3 1 8 3
up burst1-block3 1 1 64 2 0 300
up burst1-block3 1 1 1420 2 0 300
down burst4-block3 4 8 64 2 300
up paced-burst1-block3 1 1 1420 2 60000 300
down burst4-block4 4 8 1420 2 300
up burst1-block4 1 8 mix 2 0 300
up burst4-block4 4 8 64 2 0 300
up burst1-block4 1 8 64 2 0 300
up burst1-block4 1 8 1420 2 0 300
up burst4-block4 4 1 mix 2 0 300
up burst4-block4 4 1 64 2 0 300
down burst4-block4 4 1 1420 2 300
up burst4-block4 4 1 1420 2 0 300
up burst1-block4 1 1 mix 2 0 300
tcp burst1-block4 1 1 3
up paced-burst4-block4 4 1 1420 2 60000 300
tcp burst4-block4 4 8 3
up burst4-block4 4 8 1420 2 0 300
up burst1-block4 1 1 1420 2 0 300
tcp burst1-block4 1 8 3
tcp burst4-block4 4 1 3
up burst4-block4 4 8 mix 2 0 300
down burst4-block4 4 1 64 2 300
up paced-burst1-block4 1 1 1420 2 60000 300
down burst4-block4 4 8 64 2 300
up burst1-block4 1 1 64 2 0 300
up burst4-block5 4 1 mix 2 0 300
up burst1-block5 1 8 mix 2 0 300
up burst1-block5 1 1 mix 2 0 300
up burst4-block5 4 8 64 2 0 300
up burst1-block5 1 1 64 2 0 300
up burst1-block5 1 8 64 2 0 300
up burst4-block5 4 1 64 2 0 300
up burst4-block5 4 8 1420 2 0 300
up burst4-block5 4 8 mix 2 0 300
up burst1-block5 1 1 1420 2 0 300
up burst1-block5 1 8 1420 2 0 300
up burst4-block5 4 1 1420 2 0 300
up burst4-block6 4 8 64 2 0 300
up burst4-block6 4 1 64 2 0 300
up burst1-block6 1 1 64 2 0 300
up burst4-block6 4 8 mix 2 0 300
up burst4-block6 4 1 1420 2 0 300
up burst4-block6 4 8 1420 2 0 300
up burst1-block6 1 1 1420 2 0 300
up burst1-block6 1 1 mix 2 0 300
up burst1-block6 1 8 1420 2 0 300
up burst1-block6 1 8 mix 2 0 300
up burst4-block6 4 1 mix 2 0 300
up burst1-block6 1 8 64 2 0 300
up burst4-block7 4 8 1420 2 0 300
up burst1-block7 1 1 1420 2 0 300
up burst4-block7 4 1 1420 2 0 300
up burst1-block7 1 8 1420 2 0 300
up burst4-block7 4 1 mix 2 0 300
up burst4-block7 4 8 64 2 0 300
up burst4-block7 4 1 64 2 0 300
up burst1-block7 1 1 mix 2 0 300
up burst1-block7 1 8 mix 2 0 300
up burst1-block7 1 8 64 2 0 300
up burst1-block7 1 1 64 2 0 300
up burst4-block7 4 8 mix 2 0 300
up burst1-block8 1 8 mix 2 0 300
up burst1-block8 1 8 1420 2 0 300
up burst1-block8 1 1 mix 2 0 300
up burst1-block8 1 1 1420 2 0 300
up burst4-block8 4 1 mix 2 0 300
up burst4-block8 4 1 64 2 0 300
up burst4-block8 4 8 mix 2 0 300
up burst4-block8 4 8 1420 2 0 300
up burst1-block8 1 8 64 2 0 300
up burst4-block8 4 1 1420 2 0 300
up burst4-block8 4 8 64 2 0 300
up burst1-block8 1 1 64 2 0 300
up burst4-block9 4 8 64 2 0 300
up burst1-block9 1 1 64 2 0 300
up burst1-block9 1 8 64 2 0 300
up burst4-block9 4 1 1420 2 0 300
up burst4-block9 4 1 64 2 0 300
up burst1-block9 1 8 mix 2 0 300
up burst1-block9 1 1 mix 2 0 300
up burst4-block9 4 8 1420 2 0 300
up burst1-block9 1 1 1420 2 0 300
up burst1-block9 1 8 1420 2 0 300
up burst4-block9 4 8 mix 2 0 300
up burst4-block9 4 1 mix 2 0 300
