set -eu
g++ -std=c++20 -O3 -mcpu=native nearest.cpp -o nearest -ls2 -labsl_raw_logging_internal -labsl_base -labsl_strings
javac -cp /lucene.jar Reference.java
(cd hardware && sh prepare)
