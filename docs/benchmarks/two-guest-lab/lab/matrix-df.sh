. /work/runs.sh
CLIENT_ENV=FW_OUTER_DF=off; up dfoff-block0 4 1 1420 2 0 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=off; tcp dfoff-block0 4 1 2 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; up dfon-block0 4 1 1420 2 0 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; down dfoff-block0 4 1 1420 2 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; down dfon-block0 4 1 1420 2 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=on; tcp dfon-block0 4 1 2 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; tcp dfoff-block1 4 1 2 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=off; down dfoff-block1 4 1 1420 2 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=off; up dfoff-block1 4 1 1420 2 0 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; up dfon-block1 4 1 1420 2 0 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=on; down dfon-block1 4 1 1420 2 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=on; tcp dfon-block1 4 1 2 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=on; tcp dfon-block2 4 1 2 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=on; up dfon-block2 4 1 1420 2 0 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=on; down dfon-block2 4 1 1420 2 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; down dfoff-block2 4 1 1420 2 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=off; tcp dfoff-block2 4 1 2 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=off; up dfoff-block2 4 1 1420 2 0 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=off; down dfoff-block3 4 1 1420 2 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; down dfon-block3 4 1 1420 2 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; up dfoff-block3 4 1 1420 2 0 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; tcp dfon-block3 4 1 2 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; tcp dfoff-block3 4 1 2 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; up dfon-block3 4 1 1420 2 0 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; tcp dfoff-block4 4 1 2 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=off; down dfoff-block4 4 1 1420 2 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; up dfon-block4 4 1 1420 2 0 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; up dfoff-block4 4 1 1420 2 0 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; down dfon-block4 4 1 1420 2 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=on; tcp dfon-block4 4 1 2 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; up dfoff-block5 4 1 1420 2 0 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; up dfon-block5 4 1 1420 2 0 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; down dfoff-block5 4 1 1420 2 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=off; tcp dfoff-block5 4 1 2 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; tcp dfon-block5 4 1 2 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=on; down dfon-block5 4 1 1420 2 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; up dfoff-block6 4 1 1420 2 0 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; up dfon-block6 4 1 1420 2 0 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=on; tcp dfon-block6 4 1 2 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=on; down dfon-block6 4 1 1420 2 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; tcp dfoff-block6 4 1 2 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=off; down dfoff-block6 4 1 1420 2 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=off; up dfoff-block7 4 1 1420 2 0 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; tcp dfon-block7 4 1 2 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; down dfoff-block7 4 1 1420 2 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; up dfon-block7 4 1 1420 2 0 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=on; down dfon-block7 4 1 1420 2 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; tcp dfoff-block7 4 1 2 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=off; up dfoff-block8 4 1 1420 2 0 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=off; down dfoff-block8 4 1 1420 2 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; down dfon-block8 4 1 1420 2 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=on; up dfon-block8 4 1 1420 2 0 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; tcp dfoff-block8 4 1 2 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; tcp dfon-block8 4 1 2 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=on; up dfon-block9 4 1 1420 2 0 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=on; tcp dfon-block9 4 1 2 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; tcp dfoff-block9 4 1 2 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=off; up dfoff-block9 4 1 1420 2 0 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; down dfon-block9 4 1 1420 2 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; down dfoff-block9 4 1 1420 2 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=off; down dfoff-block10 4 1 1420 2 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; tcp dfon-block10 4 1 2 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; tcp dfoff-block10 4 1 2 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; up dfon-block10 4 1 1420 2 0 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; up dfoff-block10 4 1 1420 2 0 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; down dfon-block10 4 1 1420 2 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; down dfoff-block11 4 1 1420 2 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; tcp dfon-block11 4 1 2 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; up dfoff-block11 4 1 1420 2 0 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; up dfon-block11 4 1 1420 2 0 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=on; down dfon-block11 4 1 1420 2 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; tcp dfoff-block11 4 1 2 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; down dfon-block12 4 1 1420 2 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=on; tcp dfon-block12 4 1 2 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=on; up dfon-block12 4 1 1420 2 0 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; down dfoff-block12 4 1 1420 2 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=off; tcp dfoff-block12 4 1 2 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=off; up dfoff-block12 4 1 1420 2 0 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=off; up dfoff-block13 4 1 1420 2 0 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; down dfon-block13 4 1 1420 2 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; down dfoff-block13 4 1 1420 2 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; up dfon-block13 4 1 1420 2 0 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=on; tcp dfon-block13 4 1 2 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; tcp dfoff-block13 4 1 2 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; down dfon-block14 4 1 1420 2 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; tcp dfoff-block14 4 1 2 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; tcp dfon-block14 4 1 2 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; down dfoff-block14 4 1 1420 2 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=off; up dfoff-block14 4 1 1420 2 0 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; up dfon-block14 4 1 1420 2 0 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=on; tcp dfon-block15 4 1 2 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=on; up dfon-block15 4 1 1420 2 0 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=on; down dfon-block15 4 1 1420 2 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; up dfoff-block15 4 1 1420 2 0 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=off; tcp dfoff-block15 4 1 2 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=off; down dfoff-block15 4 1 1420 2 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=off; up dfoff-block16 4 1 1420 2 0 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; down dfon-block16 4 1 1420 2 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; down dfoff-block16 4 1 1420 2 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; up dfon-block16 4 1 1420 2 0 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; tcp dfoff-block16 4 1 2 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; tcp dfon-block16 4 1 2 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; up dfoff-block17 4 1 1420 2 0 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=off; down dfoff-block17 4 1 1420 2 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=off; tcp dfoff-block17 4 1 2 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; down dfon-block17 4 1 1420 2 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=on; up dfon-block17 4 1 1420 2 0 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=on; tcp dfon-block17 4 1 2 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=on; tcp dfon-block18 4 1 2 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; up dfoff-block18 4 1 1420 2 0 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; up dfon-block18 4 1 1420 2 0 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=on; down dfon-block18 4 1 1420 2 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=off; down dfoff-block18 4 1 1420 2 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=off; tcp dfoff-block18 4 1 2 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=off; up dfoff-block19 4 1 1420 2 0 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=off; tcp dfoff-block19 4 1 2 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=off; down dfoff-block19 4 1 1420 2 0 FW_OUTER_DF=off
CLIENT_ENV=FW_OUTER_DF=on; up dfon-block19 4 1 1420 2 0 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=on; down dfon-block19 4 1 1420 2 0 FW_OUTER_DF=on
CLIENT_ENV=FW_OUTER_DF=on; tcp dfon-block19 4 1 2 FW_OUTER_DF=on
