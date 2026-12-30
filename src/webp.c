/* WebP codec: VP8L lossless, VP8 lossy decode, RIFF container. */
#include "internal.h"

#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

/* VP8 tables from RFC 6386. */
static const uint8_t kf_bmode_probs[900] = {
  231, 120, 48, 89, 115, 113, 120, 152, 112, 152, 179, 64, 126, 170, 118, 46,
  70, 95, 175, 69, 143, 80, 85, 82, 72, 155, 103, 56, 58, 10, 171, 218, 189,
  17, 13, 152, 144, 71, 10, 38, 171, 213, 144, 34, 26, 114, 26, 17, 163, 44,
  195, 21, 10, 173, 121, 24, 80, 195, 26, 62, 44, 64, 85, 170, 46, 55, 19,
  136, 160, 33, 206, 71, 63, 20, 8, 114, 114, 208, 12, 9, 226, 81, 40, 11, 96,
  182, 84, 29, 16, 36, 134, 183, 89, 137, 98, 101, 106, 165, 148, 72, 187,
  100, 130, 157, 111, 32, 75, 80, 66, 102, 167, 99, 74, 62, 40, 234, 128, 41,
  53, 9, 178, 241, 141, 26, 8, 107, 104, 79, 12, 27, 217, 255, 87, 17, 7, 74,
  43, 26, 146, 73, 166, 49, 23, 157, 65, 38, 105, 160, 51, 52, 31, 115, 128,
  87, 68, 71, 44, 114, 51, 15, 186, 23, 47, 41, 14, 110, 182, 183, 21, 17,
  194, 66, 45, 25, 102, 197, 189, 23, 18, 22, 88, 88, 147, 150, 42, 46, 45,
  196, 205, 43, 97, 183, 117, 85, 38, 35, 179, 61, 39, 53, 200, 87, 26, 21,
  43, 232, 171, 56, 34, 51, 104, 114, 102, 29, 93, 77, 107, 54, 32, 26, 51, 1,
  81, 43, 31, 39, 28, 85, 171, 58, 165, 90, 98, 64, 34, 22, 116, 206, 23, 34,
  43, 166, 73, 68, 25, 106, 22, 64, 171, 36, 225, 114, 34, 19, 21, 102, 132,
  188, 16, 76, 124, 62, 18, 78, 95, 85, 57, 50, 48, 51, 193, 101, 35, 159,
  215, 111, 89, 46, 111, 60, 148, 31, 172, 219, 228, 21, 18, 111, 112, 113,
  77, 85, 179, 255, 38, 120, 114, 40, 42, 1, 196, 245, 209, 10, 25, 109, 100,
  80, 8, 43, 154, 1, 51, 26, 71, 88, 43, 29, 140, 166, 213, 37, 43, 154, 61,
  63, 30, 155, 67, 45, 68, 1, 209, 142, 78, 78, 16, 255, 128, 34, 197, 171,
  41, 40, 5, 102, 211, 183, 4, 1, 221, 51, 50, 17, 168, 209, 192, 23, 25, 82,
  125, 98, 42, 88, 104, 85, 117, 175, 82, 95, 84, 53, 89, 128, 100, 113, 101,
  45, 75, 79, 123, 47, 51, 128, 81, 171, 1, 57, 17, 5, 71, 102, 57, 53, 41,
  49, 115, 21, 2, 10, 102, 255, 166, 23, 6, 38, 33, 13, 121, 57, 73, 26, 1,
  85, 41, 10, 67, 138, 77, 110, 90, 47, 114, 101, 29, 16, 10, 85, 128, 101,
  196, 26, 57, 18, 10, 102, 102, 213, 34, 20, 43, 117, 20, 15, 36, 163, 128,
  68, 1, 26, 138, 31, 36, 171, 27, 166, 38, 44, 229, 67, 87, 58, 169, 82, 115,
  26, 59, 179, 63, 59, 90, 180, 59, 166, 93, 73, 154, 40, 40, 21, 116, 143,
  209, 34, 39, 175, 57, 46, 22, 24, 128, 1, 54, 17, 37, 47, 15, 16, 183, 34,
  223, 49, 45, 183, 46, 17, 33, 183, 6, 98, 15, 32, 183, 65, 32, 73, 115, 28,
  128, 23, 128, 205, 40, 3, 9, 115, 51, 192, 18, 6, 223, 87, 37, 9, 115, 59,
  77, 64, 21, 47, 104, 55, 44, 218, 9, 54, 53, 130, 226, 64, 90, 70, 205, 40,
  41, 23, 26, 57, 54, 57, 112, 184, 5, 41, 38, 166, 213, 30, 34, 26, 133, 152,
  116, 10, 32, 134, 75, 32, 12, 51, 192, 255, 160, 43, 51, 39, 19, 53, 221,
  26, 114, 32, 73, 255, 31, 9, 65, 234, 2, 15, 1, 118, 73, 88, 31, 35, 67,
  102, 85, 55, 186, 85, 56, 21, 23, 111, 59, 205, 45, 37, 192, 55, 38, 70,
  124, 73, 102, 1, 34, 98, 102, 61, 71, 37, 34, 53, 31, 243, 192, 69, 60, 71,
  38, 73, 119, 28, 222, 37, 68, 45, 128, 34, 1, 47, 11, 245, 171, 62, 17, 19,
  70, 146, 85, 55, 62, 70, 75, 15, 9, 9, 64, 255, 184, 119, 16, 37, 43, 37,
  154, 100, 163, 85, 160, 1, 63, 9, 92, 136, 28, 64, 32, 201, 85, 86, 6, 28,
  5, 64, 255, 25, 248, 1, 56, 8, 17, 132, 137, 255, 55, 116, 128, 58, 15, 20,
  82, 135, 57, 26, 121, 40, 164, 50, 31, 137, 154, 133, 25, 35, 218, 51, 103,
  44, 131, 131, 123, 31, 6, 158, 86, 40, 64, 135, 148, 224, 45, 183, 128, 22,
  26, 17, 131, 240, 154, 14, 1, 209, 83, 12, 13, 54, 192, 255, 68, 47, 28, 45,
  16, 21, 91, 64, 222, 7, 1, 197, 56, 21, 39, 155, 60, 138, 23, 102, 213, 85,
  26, 85, 85, 128, 128, 32, 146, 171, 18, 11, 7, 63, 144, 171, 4, 4, 246, 35,
  27, 10, 146, 174, 171, 12, 26, 128, 190, 80, 35, 99, 180, 80, 126, 54, 45,
  85, 126, 47, 87, 176, 51, 41, 20, 32, 101, 75, 128, 139, 118, 146, 116, 128,
  85, 56, 41, 15, 176, 236, 85, 37, 9, 62, 146, 36, 19, 30, 171, 255, 97, 27,
  20, 71, 30, 17, 119, 118, 255, 17, 18, 138, 101, 38, 60, 138, 55, 70, 43,
  26, 142, 138, 45, 61, 62, 219, 1, 81, 188, 64, 32, 41, 20, 117, 151, 142,
  20, 21, 163, 112, 19, 12, 61, 195, 128, 48, 4, 24,
};
static const uint8_t coeff_update_probs[1056] = {
  255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
  255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
  255, 255, 255, 176, 246, 255, 255, 255, 255, 255, 255, 255, 255, 255, 223,
  241, 252, 255, 255, 255, 255, 255, 255, 255, 255, 249, 253, 253, 255, 255,
  255, 255, 255, 255, 255, 255, 255, 244, 252, 255, 255, 255, 255, 255, 255,
  255, 255, 234, 254, 254, 255, 255, 255, 255, 255, 255, 255, 255, 253, 255,
  255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 246, 254, 255, 255, 255,
  255, 255, 255, 255, 255, 239, 253, 254, 255, 255, 255, 255, 255, 255, 255,
  255, 254, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 248, 254,
  255, 255, 255, 255, 255, 255, 255, 255, 251, 255, 254, 255, 255, 255, 255,
  255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
  255, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255, 251, 254, 254, 255,
  255, 255, 255, 255, 255, 255, 255, 254, 255, 254, 255, 255, 255, 255, 255,
  255, 255, 255, 255, 254, 253, 255, 254, 255, 255, 255, 255, 255, 255, 250,
  255, 254, 255, 254, 255, 255, 255, 255, 255, 255, 254, 255, 255, 255, 255,
  255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
  255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
  255, 255, 255, 255, 255, 255, 255, 255, 255, 217, 255, 255, 255, 255, 255,
  255, 255, 255, 255, 255, 225, 252, 241, 253, 255, 255, 254, 255, 255, 255,
  255, 234, 250, 241, 250, 253, 255, 253, 254, 255, 255, 255, 255, 254, 255,
  255, 255, 255, 255, 255, 255, 255, 255, 223, 254, 254, 255, 255, 255, 255,
  255, 255, 255, 255, 238, 253, 254, 254, 255, 255, 255, 255, 255, 255, 255,
  255, 248, 254, 255, 255, 255, 255, 255, 255, 255, 255, 249, 254, 255, 255,
  255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
  255, 255, 255, 255, 253, 255, 255, 255, 255, 255, 255, 255, 255, 255, 247,
  254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
  255, 255, 255, 255, 255, 255, 255, 253, 254, 255, 255, 255, 255, 255, 255,
  255, 255, 252, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
  255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 254, 254, 255, 255, 255,
  255, 255, 255, 255, 255, 253, 255, 255, 255, 255, 255, 255, 255, 255, 255,
  255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 254, 253,
  255, 255, 255, 255, 255, 255, 255, 255, 250, 255, 255, 255, 255, 255, 255,
  255, 255, 255, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
  255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
  255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
  255, 255, 255, 186, 251, 250, 255, 255, 255, 255, 255, 255, 255, 255, 234,
  251, 244, 254, 255, 255, 255, 255, 255, 255, 255, 251, 251, 243, 253, 254,
  255, 254, 255, 255, 255, 255, 255, 253, 254, 255, 255, 255, 255, 255, 255,
  255, 255, 236, 253, 254, 255, 255, 255, 255, 255, 255, 255, 255, 251, 253,
  253, 254, 254, 255, 255, 255, 255, 255, 255, 255, 254, 254, 255, 255, 255,
  255, 255, 255, 255, 255, 254, 254, 254, 255, 255, 255, 255, 255, 255, 255,
  255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 254, 255,
  255, 255, 255, 255, 255, 255, 255, 255, 254, 254, 255, 255, 255, 255, 255,
  255, 255, 255, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
  255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 254, 255, 255, 255,
  255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
  255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
  255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
  255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
  255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
  255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
  255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
  255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 248, 255, 255,
  255, 255, 255, 255, 255, 255, 255, 255, 250, 254, 252, 254, 255, 255, 255,
  255, 255, 255, 255, 248, 254, 249, 253, 255, 255, 255, 255, 255, 255, 255,
  255, 253, 253, 255, 255, 255, 255, 255, 255, 255, 255, 246, 253, 253, 255,
  255, 255, 255, 255, 255, 255, 255, 252, 254, 251, 254, 254, 255, 255, 255,
  255, 255, 255, 255, 254, 252, 255, 255, 255, 255, 255, 255, 255, 255, 248,
  254, 253, 255, 255, 255, 255, 255, 255, 255, 255, 253, 255, 254, 254, 255,
  255, 255, 255, 255, 255, 255, 255, 251, 254, 255, 255, 255, 255, 255, 255,
  255, 255, 245, 251, 254, 255, 255, 255, 255, 255, 255, 255, 255, 253, 253,
  254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 251, 253, 255, 255, 255,
  255, 255, 255, 255, 255, 252, 253, 254, 255, 255, 255, 255, 255, 255, 255,
  255, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 252, 255,
  255, 255, 255, 255, 255, 255, 255, 255, 249, 255, 254, 255, 255, 255, 255,
  255, 255, 255, 255, 255, 255, 254, 255, 255, 255, 255, 255, 255, 255, 255,
  255, 255, 253, 255, 255, 255, 255, 255, 255, 255, 255, 250, 255, 255, 255,
  255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
  255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 254,
  255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
  255, 255, 255, 255, 255, 255,
};
static const uint8_t default_coeff_probs[1056] = {
  128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128,
  128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128,
  128, 128, 128, 253, 136, 254, 255, 228, 219, 128, 128, 128, 128, 128, 189,
  129, 242, 255, 227, 213, 255, 219, 128, 128, 128, 106, 126, 227, 252, 214,
  209, 255, 255, 128, 128, 128, 1, 98, 248, 255, 236, 226, 255, 255, 128, 128,
  128, 181, 133, 238, 254, 221, 234, 255, 154, 128, 128, 128, 78, 134, 202,
  247, 198, 180, 255, 219, 128, 128, 128, 1, 185, 249, 255, 243, 255, 128,
  128, 128, 128, 128, 184, 150, 247, 255, 236, 224, 128, 128, 128, 128, 128,
  77, 110, 216, 255, 236, 230, 128, 128, 128, 128, 128, 1, 101, 251, 255, 241,
  255, 128, 128, 128, 128, 128, 170, 139, 241, 252, 236, 209, 255, 255, 128,
  128, 128, 37, 116, 196, 243, 228, 255, 255, 255, 128, 128, 128, 1, 204, 254,
  255, 245, 255, 128, 128, 128, 128, 128, 207, 160, 250, 255, 238, 128, 128,
  128, 128, 128, 128, 102, 103, 231, 255, 211, 171, 128, 128, 128, 128, 128,
  1, 152, 252, 255, 240, 255, 128, 128, 128, 128, 128, 177, 135, 243, 255,
  234, 225, 128, 128, 128, 128, 128, 80, 129, 211, 255, 194, 224, 128, 128,
  128, 128, 128, 1, 1, 255, 128, 128, 128, 128, 128, 128, 128, 128, 246, 1,
  255, 128, 128, 128, 128, 128, 128, 128, 128, 255, 128, 128, 128, 128, 128,
  128, 128, 128, 128, 128, 198, 35, 237, 223, 193, 187, 162, 160, 145, 155,
  62, 131, 45, 198, 221, 172, 176, 220, 157, 252, 221, 1, 68, 47, 146, 208,
  149, 167, 221, 162, 255, 223, 128, 1, 149, 241, 255, 221, 224, 255, 255,
  128, 128, 128, 184, 141, 234, 253, 222, 220, 255, 199, 128, 128, 128, 81,
  99, 181, 242, 176, 190, 249, 202, 255, 255, 128, 1, 129, 232, 253, 214, 197,
  242, 196, 255, 255, 128, 99, 121, 210, 250, 201, 198, 255, 202, 128, 128,
  128, 23, 91, 163, 242, 170, 187, 247, 210, 255, 255, 128, 1, 200, 246, 255,
  234, 255, 128, 128, 128, 128, 128, 109, 178, 241, 255, 231, 245, 255, 255,
  128, 128, 128, 44, 130, 201, 253, 205, 192, 255, 255, 128, 128, 128, 1, 132,
  239, 251, 219, 209, 255, 165, 128, 128, 128, 94, 136, 225, 251, 218, 190,
  255, 255, 128, 128, 128, 22, 100, 174, 245, 186, 161, 255, 199, 128, 128,
  128, 1, 182, 249, 255, 232, 235, 128, 128, 128, 128, 128, 124, 143, 241,
  255, 227, 234, 128, 128, 128, 128, 128, 35, 77, 181, 251, 193, 211, 255,
  205, 128, 128, 128, 1, 157, 247, 255, 236, 231, 255, 255, 128, 128, 128,
  121, 141, 235, 255, 225, 227, 255, 255, 128, 128, 128, 45, 99, 188, 251,
  195, 217, 255, 224, 128, 128, 128, 1, 1, 251, 255, 213, 255, 128, 128, 128,
  128, 128, 203, 1, 248, 255, 255, 128, 128, 128, 128, 128, 128, 137, 1, 177,
  255, 224, 255, 128, 128, 128, 128, 128, 253, 9, 248, 251, 207, 208, 255,
  192, 128, 128, 128, 175, 13, 224, 243, 193, 185, 249, 198, 255, 255, 128,
  73, 17, 171, 221, 161, 179, 236, 167, 255, 234, 128, 1, 95, 247, 253, 212,
  183, 255, 255, 128, 128, 128, 239, 90, 244, 250, 211, 209, 255, 255, 128,
  128, 128, 155, 77, 195, 248, 188, 195, 255, 255, 128, 128, 128, 1, 24, 239,
  251, 218, 219, 255, 205, 128, 128, 128, 201, 51, 219, 255, 196, 186, 128,
  128, 128, 128, 128, 69, 46, 190, 239, 201, 218, 255, 228, 128, 128, 128, 1,
  191, 251, 255, 255, 128, 128, 128, 128, 128, 128, 223, 165, 249, 255, 213,
  255, 128, 128, 128, 128, 128, 141, 124, 248, 255, 255, 128, 128, 128, 128,
  128, 128, 1, 16, 248, 255, 255, 128, 128, 128, 128, 128, 128, 190, 36, 230,
  255, 236, 255, 128, 128, 128, 128, 128, 149, 1, 255, 128, 128, 128, 128,
  128, 128, 128, 128, 1, 226, 255, 128, 128, 128, 128, 128, 128, 128, 128,
  247, 192, 255, 128, 128, 128, 128, 128, 128, 128, 128, 240, 128, 255, 128,
  128, 128, 128, 128, 128, 128, 128, 1, 134, 252, 255, 255, 128, 128, 128,
  128, 128, 128, 213, 62, 250, 255, 255, 128, 128, 128, 128, 128, 128, 55, 93,
  255, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128,
  128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128,
  128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 128, 202, 24, 213,
  235, 186, 191, 220, 160, 240, 175, 255, 126, 38, 182, 232, 169, 184, 228,
  174, 255, 187, 128, 61, 46, 138, 219, 151, 178, 240, 170, 255, 216, 128, 1,
  112, 230, 250, 199, 191, 247, 159, 255, 255, 128, 166, 109, 228, 252, 211,
  215, 255, 174, 128, 128, 128, 39, 77, 162, 232, 172, 180, 245, 178, 255,
  255, 128, 1, 52, 220, 246, 198, 199, 249, 220, 255, 255, 128, 124, 74, 191,
  243, 183, 193, 250, 221, 255, 255, 128, 24, 71, 130, 219, 154, 170, 243,
  182, 255, 255, 128, 1, 182, 225, 249, 219, 240, 255, 224, 128, 128, 128,
  149, 150, 226, 252, 216, 205, 255, 171, 128, 128, 128, 28, 108, 170, 242,
  183, 194, 254, 223, 255, 255, 128, 1, 81, 230, 252, 204, 203, 255, 192, 128,
  128, 128, 123, 102, 209, 247, 188, 196, 255, 233, 128, 128, 128, 20, 95,
  153, 243, 164, 173, 255, 203, 128, 128, 128, 1, 222, 248, 255, 216, 213,
  128, 128, 128, 128, 128, 168, 175, 246, 252, 235, 205, 255, 255, 128, 128,
  128, 47, 116, 215, 255, 211, 212, 255, 255, 128, 128, 128, 1, 121, 236, 253,
  212, 214, 255, 255, 128, 128, 128, 141, 84, 213, 252, 201, 202, 255, 219,
  128, 128, 128, 42, 80, 160, 240, 162, 185, 255, 205, 128, 128, 128, 1, 1,
  255, 128, 128, 128, 128, 128, 128, 128, 128, 244, 1, 255, 128, 128, 128,
  128, 128, 128, 128, 128, 238, 1, 255, 128, 128, 128, 128, 128, 128, 128,
  128,
};
static const uint8_t dc_q[128] = {
  4, 5, 6, 7, 8, 9, 10, 10, 11, 12, 13, 14, 15, 16, 17, 17, 18, 19, 20, 20,
  21, 21, 22, 22, 23, 23, 24, 25, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35,
  36, 37, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 46, 47, 48, 49, 50, 51, 52,
  53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 64, 65, 66, 67, 68, 69, 70, 71,
  72, 73, 74, 75, 76, 76, 77, 78, 79, 80, 81, 82, 83, 84, 85, 86, 87, 88, 89,
  91, 93, 95, 96, 98, 100, 101, 102, 104, 106, 108, 110, 112, 114, 116, 118,
  122, 124, 126, 128, 130, 132, 134, 136, 138, 140, 143, 145, 148, 151, 154,
  157,
};
static const uint16_t ac_q[128] = {
  4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23,
  24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42,
  43, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 60, 62, 64,
  66, 68, 70, 72, 74, 76, 78, 80, 82, 84, 86, 88, 90, 92, 94, 96, 98, 100,
  102, 104, 106, 108, 110, 112, 114, 116, 119, 122, 125, 128, 131, 134, 137,
  140, 143, 146, 149, 152, 155, 158, 161, 164, 167, 170, 173, 177, 181, 185,
  189, 193, 197, 201, 205, 209, 213, 217, 221, 225, 229, 234, 239, 245, 249,
  254, 259, 264, 269, 274, 279, 284,
};

/* ---- VP8L (lossless) decoder ---- */

typedef struct {
  const uint8_t *p;
  size_t n, pos, pad;
  uint64_t val;
  int nbits;
} lbr;

static void lbr_init(lbr *b, const uint8_t *p, size_t n) {
  b->p = p;
  b->n = n;
  b->pos = 0;
  b->pad = 0;
  b->val = 0;
  b->nbits = 0;
}

static void lbr_fill(lbr *b) {
  while (b->nbits <= 56) {
    if (b->pos < b->n)
      b->val |= (uint64_t)b->p[b->pos++] << b->nbits;
    else
      b->pad++;
    b->nbits += 8;
  }
}

PD_INLINE uint32_t lbr_bits(lbr *b, int n) {
  if (b->nbits < n) lbr_fill(b);
  uint32_t v = (uint32_t)b->val & ((1u << n) - 1);
  b->val >>= n;
  b->nbits -= n;
  return v;
}

static int lbr_eos(const lbr *b) {
  return (uint64_t)b->pad * 8 > (uint64_t)b->nbits;
}

/* Huffman tables: entry = len << 16 | value; root entries with len > 8
 * point to a subtable at offset value. */
#define HROOT 8
#define MAX_CACHE_BITS 11
#define NUM_LEN_CODES 24
#define NUM_DIST_CODES 40
#define GREEN_BASE (256 + NUM_LEN_CODES)

typedef struct {
  uint32_t *t;
  size_t n, cap;
} hpool;

static int64_t hpool_reserve(hpool *p, size_t k) {
  if (p->n + k > p->cap) {
    size_t c = p->cap ? p->cap : 4096;
    while (c < p->n + k) c *= 2;
    uint32_t *t = (uint32_t *)realloc(p->t, c * sizeof(uint32_t));
    if (!t) return -1;
    p->t = t;
    p->cap = c;
  }
  size_t o = p->n;
  p->n += k;
  return (int64_t)o;
}

static uint32_t rev_bits(uint32_t c, int len) {
  uint32_t r = 0;
  for (int i = 0; i < len; i++) {
    r = (r << 1) | (c & 1);
    c >>= 1;
  }
  return r;
}

/* Returns table offset in pool or -1 when the code is invalid. */
static int64_t hbuild(hpool *pl, const uint8_t *len, int n) {
  int cnt[16] = {0}, nz = 0, last = 0;
  for (int i = 0; i < n; i++)
    if (len[i]) {
      cnt[len[i]]++;
      nz++;
      last = i;
    }
  if (nz == 0) return -1;
  if (nz == 1) {
    int64_t o = hpool_reserve(pl, 1 << HROOT);
    if (o < 0) return -1;
    for (int i = 0; i < (1 << HROOT); i++) pl->t[o + i] = (uint32_t)last;
    return o;
  }
  int left = 1;
  for (int l = 1; l < 16; l++) {
    left = (left << 1) - cnt[l];
    if (left < 0) return -1;
  }
  if (left) return -1;
  uint32_t next[16];
  uint32_t code = 0;
  cnt[0] = 0;
  for (int l = 1; l < 16; l++) {
    code = (code + (uint32_t)cnt[l - 1]) << 1;
    next[l] = code;
  }
  static const int max_alpha = GREEN_BASE + (1 << MAX_CACHE_BITS);
  uint16_t codes[GREEN_BASE + (1 << MAX_CACHE_BITS)];
  uint8_t maxl[1 << HROOT];
  uint32_t soff[1 << HROOT];
  memset(maxl, 0, sizeof(maxl));
  if (n > max_alpha) return -1;
  for (int i = 0; i < n; i++) {
    int l = len[i];
    if (!l) continue;
    codes[i] = (uint16_t)rev_bits(next[l]++, l);
    if (l > HROOT) {
      int p = codes[i] & ((1 << HROOT) - 1);
      if (l > maxl[p]) maxl[p] = (uint8_t)l;
    }
  }
  size_t size = 1 << HROOT;
  for (int p = 0; p < (1 << HROOT); p++)
    if (maxl[p]) {
      soff[p] = (uint32_t)size;
      size += (size_t)1 << (maxl[p] - HROOT);
    }
  int64_t o = hpool_reserve(pl, size);
  if (o < 0) return -1;
  uint32_t *t = pl->t + o;
  for (int p = 0; p < (1 << HROOT); p++)
    if (maxl[p]) t[p] = (uint32_t)maxl[p] << 16 | soff[p];
  for (int i = 0; i < n; i++) {
    int l = len[i];
    if (!l) continue;
    uint32_t e = (uint32_t)l << 16 | (uint32_t)i, c = codes[i];
    if (l <= HROOT) {
      for (uint32_t k = c; k < (1u << HROOT); k += 1u << l) t[k] = e;
    } else {
      uint32_t p = c & ((1 << HROOT) - 1), hi = c >> HROOT;
      uint32_t sb = (uint32_t)maxl[p] - HROOT;
      for (uint32_t k = hi; k < (1u << sb); k += 1u << (l - HROOT))
        t[soff[p] + k] = e;
    }
  }
  return o;
}

PD_INLINE int hdec(lbr *b, const uint32_t *t) {
  if (b->nbits < 32) lbr_fill(b);
  uint32_t e = t[b->val & ((1 << HROOT) - 1)];
  uint32_t l = e >> 16;
  if (l > HROOT) {
    uint32_t sub = (uint32_t)(b->val >> HROOT) & ((1u << (l - HROOT)) - 1);
    e = t[(e & 0xffff) + sub];
    l = e >> 16;
  }
  b->val >>= l;
  b->nbits -= (int)l;
  return (int)(e & 0xffff);
}

static const uint8_t kCLOrder[19] = {17, 18, 0, 1,  2,  3,  4,  5,  16, 6,
                                     7,  8,  9, 10, 11, 12, 13, 14, 15};

static const int8_t kDistMap[120][2] = {
    {0, 1},  {1, 0},  {1, 1},  {-1, 1}, {0, 2},  {2, 0},  {1, 2},  {-1, 2},
    {2, 1},  {-2, 1}, {2, 2},  {-2, 2}, {0, 3},  {3, 0},  {1, 3},  {-1, 3},
    {3, 1},  {-3, 1}, {2, 3},  {-2, 3}, {3, 2},  {-3, 2}, {0, 4},  {4, 0},
    {1, 4},  {-1, 4}, {4, 1},  {-4, 1}, {3, 3},  {-3, 3}, {2, 4},  {-2, 4},
    {4, 2},  {-4, 2}, {0, 5},  {3, 4},  {-3, 4}, {4, 3},  {-4, 3}, {5, 0},
    {1, 5},  {-1, 5}, {5, 1},  {-5, 1}, {2, 5},  {-2, 5}, {5, 2},  {-5, 2},
    {4, 4},  {-4, 4}, {3, 5},  {-3, 5}, {5, 3},  {-5, 3}, {0, 6},  {6, 0},
    {1, 6},  {-1, 6}, {6, 1},  {-6, 1}, {2, 6},  {-2, 6}, {6, 2},  {-6, 2},
    {4, 5},  {-4, 5}, {5, 4},  {-5, 4}, {3, 6},  {-3, 6}, {6, 3},  {-6, 3},
    {0, 7},  {7, 0},  {1, 7},  {-1, 7}, {5, 5},  {-5, 5}, {7, 1},  {-7, 1},
    {4, 6},  {-4, 6}, {6, 4},  {-6, 4}, {2, 7},  {-2, 7}, {7, 2},  {-7, 2},
    {3, 7},  {-3, 7}, {7, 3},  {-7, 3}, {5, 6},  {-5, 6}, {6, 5},  {-6, 5},
    {8, 0},  {4, 7},  {-4, 7}, {7, 4},  {-7, 4}, {8, 1},  {8, 2},  {6, 6},
    {-6, 6}, {8, 3},  {5, 7},  {-5, 7}, {7, 5},  {-7, 5}, {8, 4},  {6, 7},
    {-6, 7}, {7, 6},  {-7, 6}, {8, 5},  {7, 7},  {-7, 7}, {8, 6},  {8, 7}};

static int read_code(lbr *b, int alpha, hpool *pl, hpool *tmp,
                     int64_t *off) {
  uint8_t lens[GREEN_BASE + (1 << MAX_CACHE_BITS)];
  memset(lens, 0, (size_t)alpha);
  if (lbr_bits(b, 1)) {
    int ns = (int)lbr_bits(b, 1) + 1;
    int first8 = (int)lbr_bits(b, 1);
    int s0 = (int)lbr_bits(b, 1 + 7 * first8);
    if (s0 < alpha) lens[s0] = 1;
    if (ns == 2) {
      int s1 = (int)lbr_bits(b, 8);
      if (s1 < alpha) lens[s1] = 1;
    }
  } else {
    uint8_t cl[19] = {0};
    int ncl = 4 + (int)lbr_bits(b, 4);
    for (int i = 0; i < ncl; i++) cl[kCLOrder[i]] = (uint8_t)lbr_bits(b, 3);
    tmp->n = 0;
    int64_t co = hbuild(tmp, cl, 19);
    if (co < 0) return PD_ERR_CORRUPT;
    const uint32_t *ct = tmp->t + co;
    int max_sym = alpha;
    if (lbr_bits(b, 1)) {
      int lb = 2 + 2 * (int)lbr_bits(b, 3);
      max_sym = 2 + (int)lbr_bits(b, lb);
      if (max_sym > alpha) return PD_ERR_CORRUPT;
    }
    int sym = 0, prev = 8;
    while (sym < alpha) {
      if (max_sym-- == 0) break;
      int c = hdec(b, ct);
      if (c < 16) {
        lens[sym++] = (uint8_t)c;
        if (c) prev = c;
      } else {
        int rep, val = 0;
        if (c == 16) {
          rep = 3 + (int)lbr_bits(b, 2);
          val = prev;
        } else if (c == 17) {
          rep = 3 + (int)lbr_bits(b, 3);
        } else {
          rep = 11 + (int)lbr_bits(b, 7);
        }
        if (sym + rep > alpha) return PD_ERR_CORRUPT;
        while (rep--) lens[sym++] = (uint8_t)val;
      }
      if (lbr_eos(b)) return PD_ERR_CORRUPT;
    }
  }
  if (lbr_eos(b)) return PD_ERR_CORRUPT;
  *off = hbuild(pl, lens, alpha);
  return *off < 0 ? PD_ERR_CORRUPT : PD_OK;
}

typedef struct {
  int type, bits, xs;
  uint32_t *data;
} ltrans;

typedef struct {
  lbr br;
  hpool pool, tmp;
  ltrans tr[4];
  int ntr, seen;
} ldec;

static uint32_t subsz(uint32_t size, int bits) {
  return (size + (1u << bits) - 1) >> bits;
}

PD_INLINE uint32_t prefix_val(lbr *b, int sym) {
  if (sym < 4) return (uint32_t)sym + 1;
  int eb = (sym - 2) >> 1;
  uint32_t off = (uint32_t)(2 + (sym & 1)) << eb;
  return off + lbr_bits(b, eb) + 1;
}

static int l_stream(ldec *d, uint32_t xs, uint32_t ys, int level0,
                    uint32_t **out, uint32_t *out_xs);

static int l_pixels(ldec *d, uint32_t *px, uint32_t xs, uint32_t ys,
                    int cbits, const uint32_t *meta, int mbits, uint32_t mxs,
                    const int32_t *gmap, const int64_t *goff) {
  lbr *b = &d->br;
  uint32_t cache[1 << MAX_CACHE_BITS];
  const int cshift = 32 - cbits;
  const uint32_t csize = cbits ? 1u << cbits : 0;
  const size_t total = (size_t)xs * ys;
  size_t pos = 0;
  uint32_t x = 0, y = 0;
  const uint32_t mmask = meta ? (1u << mbits) - 1 : ~0u;
  const uint32_t *t0, *t1, *t2, *t3, *t4;
  int g = 0;
  if (cbits) memset(cache, 0, sizeof(uint32_t) * csize);
#define SETG()                                                    \
  do {                                                            \
    g = meta ? gmap[meta[(y >> mbits) * mxs + (x >> mbits)]] : 0; \
    t0 = d->pool.t + goff[g * 5];                                 \
    t1 = d->pool.t + goff[g * 5 + 1];                             \
    t2 = d->pool.t + goff[g * 5 + 2];                             \
    t3 = d->pool.t + goff[g * 5 + 3];                             \
    t4 = d->pool.t + goff[g * 5 + 4];                             \
  } while (0)
  SETG();
  while (pos < total) {
    if ((x & mmask) == 0) SETG();
    int code = hdec(b, t0);
    if (code < 256) {
      uint32_t r = (uint32_t)hdec(b, t1);
      uint32_t bl = (uint32_t)hdec(b, t2);
      uint32_t a = (uint32_t)hdec(b, t3);
      uint32_t c = a << 24 | r << 16 | (uint32_t)code << 8 | bl;
      px[pos++] = c;
      if (cbits) cache[(c * 0x1e35a7bdu) >> cshift] = c;
      if (++x >= xs) {
        x = 0;
        y++;
        if (lbr_eos(b)) return PD_ERR_CORRUPT;
      }
    } else if (code < GREEN_BASE) {
      uint32_t len = prefix_val(b, code - 256);
      int dsym = hdec(b, t4);
      uint32_t dc = prefix_val(b, dsym);
      size_t dist;
      if (dc > 120) {
        dist = dc - 120;
      } else {
        int64_t dd = kDistMap[dc - 1][0] + (int64_t)kDistMap[dc - 1][1] * xs;
        dist = dd >= 1 ? (size_t)dd : 1;
      }
      if (lbr_eos(b)) return PD_ERR_CORRUPT;
      if (dist > pos || len > total - pos) return PD_ERR_CORRUPT;
      uint32_t *dst = px + pos;
      const uint32_t *src = dst - dist;
      for (uint32_t i = 0; i < len; i++) dst[i] = src[i];
      if (cbits)
        for (uint32_t i = 0; i < len; i++)
          cache[(dst[i] * 0x1e35a7bdu) >> cshift] = dst[i];
      pos += len;
      x += len;
      while (x >= xs) {
        x -= xs;
        y++;
      }
      if (pos < total) SETG();
    } else {
      uint32_t key = (uint32_t)code - GREEN_BASE;
      if (key >= csize) return PD_ERR_CORRUPT;
      uint32_t c = cache[key];
      px[pos++] = c;
      if (++x >= xs) {
        x = 0;
        y++;
        if (lbr_eos(b)) return PD_ERR_CORRUPT;
      }
    }
  }
#undef SETG
  (void)g;
  return lbr_eos(b) ? PD_ERR_CORRUPT : PD_OK;
}

static int l_codes_and_pixels(ldec *d, uint32_t xs, uint32_t ys, int level0,
                              uint32_t *px) {
  lbr *b = &d->br;
  int cbits = 0, err = PD_OK;
  uint32_t *meta = NULL;
  int mbits = 0;
  uint32_t mxs = 0;
  int32_t *gmap = NULL;
  int64_t *goff = NULL;
  int ngroups = 1, nused = 1;
  if (lbr_bits(b, 1)) {
    cbits = (int)lbr_bits(b, 4);
    if (cbits < 1 || cbits > MAX_CACHE_BITS) return PD_ERR_CORRUPT;
  }
  if (level0 && lbr_bits(b, 1)) {
    mbits = (int)lbr_bits(b, 3) + 2;
    mxs = subsz(xs, mbits);
    uint32_t mys = subsz(ys, mbits), tmpx;
    err = l_stream(d, mxs, mys, 0, &meta, &tmpx);
    if (err) return err;
    size_t mn = (size_t)mxs * mys;
    int maxg = 0;
    for (size_t i = 0; i < mn; i++) {
      meta[i] = (meta[i] >> 8) & 0xffff;
      if ((int)meta[i] > maxg) maxg = (int)meta[i];
    }
    ngroups = maxg + 1;
    gmap = (int32_t *)malloc(sizeof(int32_t) * (size_t)ngroups);
    if (!gmap) {
      free(meta);
      return PD_ERR_NOMEM;
    }
    for (int i = 0; i < ngroups; i++) gmap[i] = -1;
    nused = 0;
    for (size_t i = 0; i < mn; i++)
      if (gmap[meta[i]] < 0) gmap[meta[i]] = nused++;
  }
  if (lbr_eos(b)) {
    err = PD_ERR_CORRUPT;
    goto done;
  }
  goff = (int64_t *)malloc(sizeof(int64_t) * 5 * (size_t)nused);
  if (!goff) {
    err = PD_ERR_NOMEM;
    goto done;
  }
  d->pool.n = 0;
  {
    const int alphas[5] = {GREEN_BASE + (cbits ? 1 << cbits : 0), 256, 256,
                           256, NUM_DIST_CODES};
    for (int gi = 0; gi < ngroups; gi++) {
      int slot = gmap ? gmap[gi] : 0;
      size_t save = d->pool.n;
      for (int k = 0; k < 5; k++) {
        int64_t off;
        err = read_code(b, alphas[k], &d->pool, &d->tmp, &off);
        if (err) goto done;
        if (slot >= 0) goff[slot * 5 + k] = off;
      }
      if (slot < 0) d->pool.n = save;
    }
  }
  err = l_pixels(d, px, xs, ys, cbits, meta, mbits, mxs, gmap, goff);
done:
  free(meta);
  free(gmap);
  free(goff);
  return err;
}

static int l_stream(ldec *d, uint32_t xs, uint32_t ys, int level0,
                    uint32_t **out, uint32_t *out_xs) {
  lbr *b = &d->br;
  int err;
  uint32_t cur = xs;
  *out = NULL;
  if (level0) {
    while (lbr_bits(b, 1)) {
      int type = (int)lbr_bits(b, 2);
      if (d->seen & (1 << type)) return PD_ERR_CORRUPT;
      d->seen |= 1 << type;
      ltrans *t = &d->tr[d->ntr++];
      t->type = type;
      t->xs = (int)cur;
      t->data = NULL;
      t->bits = 0;
      uint32_t tx;
      if (type == 0 || type == 1) {
        t->bits = (int)lbr_bits(b, 3) + 2;
        err = l_stream(d, subsz(cur, t->bits), subsz(ys, t->bits), 0,
                       &t->data, &tx);
        if (err) return err;
      } else if (type == 3) {
        int nc = (int)lbr_bits(b, 8) + 1;
        int bits = nc > 16 ? 0 : nc > 4 ? 1 : nc > 2 ? 2 : 3;
        uint32_t *pal;
        err = l_stream(d, (uint32_t)nc, 1, 0, &pal, &tx);
        if (err) return err;
        t->data = (uint32_t *)calloc(256, sizeof(uint32_t));
        if (!t->data) {
          free(pal);
          return PD_ERR_NOMEM;
        }
        t->data[0] = pal[0];
        for (int i = 1; i < nc; i++) {
          uint32_t p = pal[i], q = t->data[i - 1];
          t->data[i] = (((p & 0xff00ff00u) + (q & 0xff00ff00u)) & 0xff00ff00u) |
                       (((p & 0x00ff00ffu) + (q & 0x00ff00ffu)) & 0x00ff00ffu);
        }
        free(pal);
        t->bits = bits;
        cur = subsz(cur, bits);
      }
      if (lbr_eos(b)) return PD_ERR_CORRUPT;
    }
  }
  size_t np = (size_t)cur * ys;
  uint32_t *px = (uint32_t *)malloc(np * sizeof(uint32_t) + 4);
  if (!px) return PD_ERR_NOMEM;
  err = l_codes_and_pixels(d, cur, ys, level0, px);
  if (err) {
    free(px);
    return err;
  }
  *out = px;
  *out_xs = cur;
  return PD_OK;
}

PD_INLINE uint32_t add_px(uint32_t a, uint32_t b) {
  return (((a & 0xff00ff00u) + (b & 0xff00ff00u)) & 0xff00ff00u) |
         (((a & 0x00ff00ffu) + (b & 0x00ff00ffu)) & 0x00ff00ffu);
}
PD_INLINE uint32_t sub_px(uint32_t a, uint32_t b) {
  return (((a | 0x00ff00ffu) - (b & 0xff00ff00u)) & 0xff00ff00u) |
         (((a | 0xff00ff00u) - (b & 0x00ff00ffu)) & 0x00ff00ffu);
}
PD_INLINE uint32_t avg2(uint32_t a, uint32_t b) {
  return (((a ^ b) & 0xfefefefeu) >> 1) + (a & b);
}
PD_INLINE int clip255(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
PD_INLINE uint32_t sel_px(uint32_t l, uint32_t t, uint32_t tl) {
  int s = 0;
  for (int sh = 0; sh < 32; sh += 8) {
    int a = (int)(t >> sh & 255), bb = (int)(l >> sh & 255);
    int c = (int)(tl >> sh & 255);
    s += abs(bb - c) - abs(a - c);
  }
  return s <= 0 ? t : l;
}
PD_INLINE uint32_t clamp_full(uint32_t a, uint32_t b, uint32_t c) {
  uint32_t r = 0;
  for (int sh = 0; sh < 32; sh += 8) {
    int v = (int)(a >> sh & 255) + (int)(b >> sh & 255) - (int)(c >> sh & 255);
    r |= (uint32_t)clip255(v) << sh;
  }
  return r;
}
PD_INLINE uint32_t clamp_half(uint32_t a, uint32_t b) {
  uint32_t r = 0;
  for (int sh = 0; sh < 32; sh += 8) {
    int x = (int)(a >> sh & 255), y = (int)(b >> sh & 255);
    r |= (uint32_t)clip255(x + (x - y) / 2) << sh;
  }
  return r;
}

/* Predictor for mode m given left, top row pointer (top[0] = T). */
PD_INLINE uint32_t predict(int m, uint32_t L, const uint32_t *top) {
  switch (m) {
    case 1: return L;
    case 2: return top[0];
    case 3: return top[1];
    case 4: return top[-1];
    case 5: return avg2(avg2(L, top[1]), top[0]);
    case 6: return avg2(L, top[-1]);
    case 7: return avg2(L, top[0]);
    case 8: return avg2(top[-1], top[0]);
    case 9: return avg2(top[0], top[1]);
    case 10: return avg2(avg2(L, top[-1]), avg2(top[0], top[1]));
    case 11: return sel_px(L, top[0], top[-1]);
    case 12: return clamp_full(L, top[0], top[-1]);
    case 13: return clamp_half(avg2(L, top[0]), top[-1]);
    default: return 0xff000000u;
  }
}

static void inv_predictor(const ltrans *t, uint32_t *px, uint32_t w,
                          uint32_t h) {
  px[0] = add_px(px[0], 0xff000000u);
  for (uint32_t x = 1; x < w; x++) px[x] = add_px(px[x], px[x - 1]);
  uint32_t tw = subsz(w, t->bits);
  for (uint32_t y = 1; y < h; y++) {
    uint32_t *row = px + (size_t)y * w;
    const uint32_t *up = row - w;
    const uint32_t *modes = t->data + (size_t)(y >> t->bits) * tw;
    row[0] = add_px(row[0], up[0]);
    for (uint32_t x = 1; x < w; x++) {
      int m = (int)(modes[x >> t->bits] >> 8) & 15;
      row[x] = add_px(row[x], predict(m, row[x - 1], up + x));
    }
  }
}

PD_INLINE int ct_delta(int8_t pred, int8_t c) { return ((int)pred * c) >> 5; }

static void inv_cross(const ltrans *t, uint32_t *px, uint32_t w, uint32_t h) {
  uint32_t tw = subsz(w, t->bits);
  for (uint32_t y = 0; y < h; y++) {
    uint32_t *row = px + (size_t)y * w;
    const uint32_t *m = t->data + (size_t)(y >> t->bits) * tw;
    for (uint32_t x = 0; x < w; x++) {
      uint32_t c = m[x >> t->bits];
      int8_t g2r = (int8_t)(c & 255), g2b = (int8_t)(c >> 8 & 255);
      int8_t r2b = (int8_t)(c >> 16 & 255);
      uint32_t a = row[x];
      int8_t g = (int8_t)(a >> 8);
      int r = (int)(a >> 16 & 255), b = (int)(a & 255);
      r = (r + ct_delta(g2r, g)) & 255;
      b = (b + ct_delta(g2b, g)) & 255;
      b = (b + ct_delta(r2b, (int8_t)r)) & 255;
      row[x] = (a & 0xff00ff00u) | (uint32_t)r << 16 | (uint32_t)b;
    }
  }
}

static void l_free_transforms(ldec *d) {
  for (int i = 0; i < d->ntr; i++) free(d->tr[i].data);
  d->ntr = 0;
}

/* Decodes a VP8L image stream (no header) of w x h into ARGB. */
static int l_decode_body(const uint8_t *p, size_t n, uint32_t w, uint32_t h,
                         size_t hdr_bytes, uint32_t **argb) {
  ldec d;
  memset(&d, 0, sizeof(d));
  lbr_init(&d.br, p, n);
  if (hdr_bytes) {
    lbr_bits(&d.br, 20);
    lbr_bits(&d.br, 20);
  }
  uint32_t *img = NULL, xs = 0;
  int err = l_stream(&d, w, h, 1, &img, &xs);
  free(d.pool.t);
  free(d.tmp.t);
  if (err) {
    l_free_transforms(&d);
    return err;
  }
  for (int i = d.ntr - 1; i >= 0; i--) {
    const ltrans *t = &d.tr[i];
    uint32_t tw = (uint32_t)t->xs;
    if (t->type == 0) {
      inv_predictor(t, img, tw, h);
    } else if (t->type == 1) {
      inv_cross(t, img, tw, h);
    } else if (t->type == 2) {
      size_t np = (size_t)tw * h;
      for (size_t k = 0; k < np; k++) {
        uint32_t a = img[k], g = (a >> 8) & 255;
        img[k] = (a & 0xff00ff00u) | (((a & 0x00ff00ffu) + (g << 16 | g)) &
                                      0x00ff00ffu);
      }
    } else {
      int bits = t->bits;
      uint32_t inw = subsz(tw, bits);
      uint32_t *o = img;
      if (bits) {
        o = (uint32_t *)malloc((size_t)tw * h * sizeof(uint32_t) + 4);
        if (!o) {
          free(img);
          l_free_transforms(&d);
          return PD_ERR_NOMEM;
        }
      }
      int bpp = 8 >> bits;
      uint32_t cmask = (1u << bits) - 1, bmask = (1u << bpp) - 1;
      for (uint32_t y = 0; y < h; y++) {
        const uint32_t *src = img + (size_t)y * inw;
        uint32_t *dst = o + (size_t)y * tw;
        uint32_t packed = 0;
        for (uint32_t x = 0; x < tw; x++) {
          if ((x & cmask) == 0) packed = (*src++ >> 8) & 255;
          dst[x] = t->data[packed & bmask];
          packed >>= bpp;
        }
      }
      if (o != img) {
        free(img);
        img = o;
      }
    }
  }
  l_free_transforms(&d);
  *argb = img;
  return PD_OK;
}

static int vp8l_header(const uint8_t *p, size_t n, uint32_t *w, uint32_t *h,
                       int *alpha) {
  if (n < 5 || p[0] != 0x2f) return PD_ERR_CORRUPT;
  uint32_t v = pd_rd_le32(p + 1);
  *w = (v & 0x3fff) + 1;
  *h = ((v >> 14) & 0x3fff) + 1;
  *alpha = (int)(v >> 28) & 1;
  if (v >> 29) return PD_ERR_CORRUPT;
  return PD_OK;
}

/* ---- VP8 (lossy) decoder ---- */

typedef struct {
  const uint8_t *p, *end;
  uint64_t value;
  int bits;
  uint32_t range;
  int eof;
} vbr;

static void vbr_init(vbr *b, const uint8_t *p, size_t n) {
  b->p = p;
  b->end = p + n;
  b->value = 0;
  b->bits = -8;
  b->range = 255;
  b->eof = 0;
}

static void vbr_load(vbr *b) {
  while (b->bits < 40 && b->p < b->end) {
    b->value = (b->value << 8) | *b->p++;
    b->bits += 8;
  }
  if (b->bits < 0) {
    b->value <<= 8;
    b->bits += 8;
    b->eof = 1;
  }
}

static const uint8_t kNorm[256] = {
    0, 7, 6, 6, 5, 5, 5, 5, 4, 4, 4, 4, 4, 4, 4, 4, 3, 3, 3, 3, 3, 3, 3, 3,
    3, 3, 3, 3, 3, 3, 3, 3, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,
    2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
    1, 1, 1, 1, 1, 1, 1, 1};

PD_INLINE int vget(vbr *b, int prob) {
  if (b->bits < 0) vbr_load(b);
  uint32_t split = 1 + (((b->range - 1) * (uint32_t)prob) >> 8);
  uint64_t bs = (uint64_t)split << b->bits;
  int bit;
  if (b->value >= bs) {
    b->range -= split;
    b->value -= bs;
    bit = 1;
  } else {
    b->range = split;
    bit = 0;
  }
  int sh = kNorm[b->range];
  b->range <<= sh;
  b->bits -= sh;
  return bit;
}

static uint32_t vlit(vbr *b, int n) {
  uint32_t v = 0;
  while (n--) v = (v << 1) | (uint32_t)vget(b, 128);
  return v;
}

static int vsigned(vbr *b, int n) {
  int v = (int)vlit(b, n);
  return vget(b, 128) ? -v : v;
}

enum { M_DC = 0, M_TM, M_VE, M_HE, M_LD, M_RD, M_VR, M_VL, M_HD, M_HU };

static const int8_t kBmodeTree[18] = {
    -M_DC, 2, -M_TM, 4, -M_VE, 6, 8, 12, -M_HE, 10,
    -M_RD, -M_VR, -M_LD, 14, -M_VL, 16, -M_HD, -M_HU};

static const uint8_t kBands[17] = {0, 1, 2, 3, 6, 4, 5, 6, 6,
                                   6, 6, 6, 6, 6, 6, 7, 0};
static const uint8_t kZigzag[16] = {0, 1,  4,  8,  5, 2,  3,  6,
                                    9, 12, 13, 10, 7, 11, 14, 15};
static const uint8_t kCat3[] = {173, 148, 140, 0};
static const uint8_t kCat4[] = {176, 155, 140, 135, 0};
static const uint8_t kCat5[] = {180, 157, 141, 134, 130, 0};
static const uint8_t kCat6[] = {254, 254, 243, 230, 196, 177,
                                153, 140, 133, 130, 129, 0};
static const uint8_t *const kCat3456[4] = {kCat3, kCat4, kCat5, kCat6};

#define BPS 32

typedef struct {
  uint8_t limit, ilevel, hev;
} vfstr;

typedef struct {
  int w, h, mbw, mbh;
  vbr br;
  vbr parts[8];
  int nparts;
  int use_seg, update_map, abs_delta;
  int seg_q[4], seg_lf[4];
  uint8_t seg_prob[3];
  int simple, level, sharp, use_lf_delta;
  int ref_lf[4], mode_lf[4];
  int dq[4][3][2];
  uint8_t prob[4][8][3][11];
  int use_skip, skip_p;
  int ftype;
  vfstr fs[4][2];
  uint8_t *Y, *U, *V;
  size_t ys, uvs;
  uint8_t *intra_t, *nz_t, *mbinfo;
  uint8_t intra_l[4], nz_l[9];
} vp8d;

static int qclip(int v, int m) { return v < 0 ? 0 : v > m ? m : v; }

static void vp8_fstrengths(vp8d *d) {
  for (int s = 0; s < 4; s++) {
    int base = d->level;
    if (d->use_seg) {
      base = d->seg_lf[s];
      if (!d->abs_delta) base += d->level;
    }
    for (int i4 = 0; i4 < 2; i4++) {
      vfstr *f = &d->fs[s][i4];
      int lv = base;
      if (d->use_lf_delta) {
        lv += d->ref_lf[0];
        if (i4) lv += d->mode_lf[0];
      }
      lv = lv < 0 ? 0 : lv > 63 ? 63 : lv;
      if (lv > 0) {
        int il = lv;
        if (d->sharp > 0) {
          il >>= d->sharp > 4 ? 2 : 1;
          if (il > 9 - d->sharp) il = 9 - d->sharp;
        }
        if (il < 1) il = 1;
        f->ilevel = (uint8_t)il;
        f->limit = (uint8_t)(2 * lv + il);
        f->hev = lv >= 40 ? 2 : lv >= 15 ? 1 : 0;
      } else {
        f->limit = 0;
        f->ilevel = 0;
        f->hev = 0;
      }
    }
  }
}

static int vp8_parse_header(vp8d *d, const uint8_t *buf, size_t n) {
  if (n < 10) return PD_ERR_CORRUPT;
  uint32_t bits = buf[0] | (uint32_t)buf[1] << 8 | (uint32_t)buf[2] << 16;
  int key = !(bits & 1), profile = (bits >> 1) & 7, show = (bits >> 4) & 1;
  uint32_t p0 = bits >> 5;
  if (!key) return PD_ERR_UNSUPPORTED;
  if (profile > 3 || !show) return PD_ERR_CORRUPT;
  if (buf[3] != 0x9d || buf[4] != 0x01 || buf[5] != 0x2a)
    return PD_ERR_CORRUPT;
  d->w = (int)(pd_rd_le16(buf + 6) & 0x3fff);
  d->h = (int)(pd_rd_le16(buf + 8) & 0x3fff);
  if (!d->w || !d->h) return PD_ERR_CORRUPT;
  d->mbw = (d->w + 15) >> 4;
  d->mbh = (d->h + 15) >> 4;
  buf += 10;
  n -= 10;
  if (p0 > n) return PD_ERR_CORRUPT;
  vbr *br = &d->br;
  vbr_init(br, buf, p0);
  vlit(br, 1);
  vlit(br, 1);
  d->use_seg = (int)vlit(br, 1);
  d->update_map = 0;
  d->abs_delta = 0;
  memset(d->seg_q, 0, sizeof(d->seg_q));
  memset(d->seg_lf, 0, sizeof(d->seg_lf));
  memset(d->seg_prob, 255, 3);
  if (d->use_seg) {
    d->update_map = (int)vlit(br, 1);
    if (vlit(br, 1)) {
      d->abs_delta = (int)vlit(br, 1);
      for (int s = 0; s < 4; s++) d->seg_q[s] = vlit(br, 1) ? vsigned(br, 7) : 0;
      for (int s = 0; s < 4; s++)
        d->seg_lf[s] = vlit(br, 1) ? vsigned(br, 6) : 0;
    }
    if (d->update_map)
      for (int s = 0; s < 3; s++)
        d->seg_prob[s] = vlit(br, 1) ? (uint8_t)vlit(br, 8) : 255;
  }
  d->simple = (int)vlit(br, 1);
  d->level = (int)vlit(br, 6);
  d->sharp = (int)vlit(br, 3);
  d->use_lf_delta = (int)vlit(br, 1);
  memset(d->ref_lf, 0, sizeof(d->ref_lf));
  memset(d->mode_lf, 0, sizeof(d->mode_lf));
  if (d->use_lf_delta && vlit(br, 1)) {
    for (int i = 0; i < 4; i++)
      if (vlit(br, 1)) d->ref_lf[i] = vsigned(br, 6);
    for (int i = 0; i < 4; i++)
      if (vlit(br, 1)) d->mode_lf[i] = vsigned(br, 6);
  }
  d->ftype = d->level == 0 ? 0 : d->simple ? 1 : 2;
  const uint8_t *pb = buf + p0;
  size_t left = n - p0;
  int last = (1 << vlit(br, 2)) - 1;
  d->nparts = last + 1;
  if (left < (size_t)3 * last) return PD_ERR_CORRUPT;
  const uint8_t *sz = pb, *ps = pb + 3 * last;
  left -= (size_t)3 * last;
  for (int p = 0; p < last; p++) {
    size_t psz = sz[0] | (size_t)sz[1] << 8 | (size_t)sz[2] << 16;
    if (psz > left) psz = left;
    vbr_init(&d->parts[p], ps, psz);
    ps += psz;
    left -= psz;
    sz += 3;
  }
  if (!left) return PD_ERR_CORRUPT;
  vbr_init(&d->parts[last], ps, left);
  int q0 = (int)vlit(br, 7);
  int dy1dc = vlit(br, 1) ? vsigned(br, 4) : 0;
  int dy2dc = vlit(br, 1) ? vsigned(br, 4) : 0;
  int dy2ac = vlit(br, 1) ? vsigned(br, 4) : 0;
  int duvdc = vlit(br, 1) ? vsigned(br, 4) : 0;
  int duvac = vlit(br, 1) ? vsigned(br, 4) : 0;
  for (int s = 0; s < 4; s++) {
    int q = q0;
    if (d->use_seg) {
      q = d->seg_q[s];
      if (!d->abs_delta) q += q0;
    }
    d->dq[s][0][0] = dc_q[qclip(q + dy1dc, 127)];
    d->dq[s][0][1] = ac_q[qclip(q, 127)];
    d->dq[s][1][0] = dc_q[qclip(q + dy2dc, 127)] * 2;
    d->dq[s][1][1] = (ac_q[qclip(q + dy2ac, 127)] * 101581) >> 16;
    if (d->dq[s][1][1] < 8) d->dq[s][1][1] = 8;
    d->dq[s][2][0] = dc_q[qclip(q + duvdc, 117)];
    d->dq[s][2][1] = ac_q[qclip(q + duvac, 127)];
  }
  vlit(br, 1);
  for (int t = 0, i = 0; t < 4; t++)
    for (int b = 0; b < 8; b++)
      for (int c = 0; c < 3; c++)
        for (int p = 0; p < 11; p++, i++)
          d->prob[t][b][c][p] = vget(br, coeff_update_probs[i])
                                    ? (uint8_t)vlit(br, 8)
                                    : default_coeff_probs[i];
  d->use_skip = (int)vlit(br, 1);
  d->skip_p = d->use_skip ? (int)vlit(br, 8) : 0;
  if (br->eof) return PD_ERR_CORRUPT;
  vp8_fstrengths(d);
  return PD_OK;
}

static int vp8_coeffs(vbr *b, const uint8_t (*prob)[3][11], int ctx,
                      const int *dq, int n, int16_t *out) {
  const uint8_t *p = prob[kBands[n]][ctx];
  for (; n < 16; ++n) {
    if (!vget(b, p[0])) return n;
    while (!vget(b, p[1])) {
      p = prob[kBands[++n]][0];
      if (n == 16) return 16;
    }
    const uint8_t(*pc)[11] = prob[kBands[n + 1]];
    int v;
    if (!vget(b, p[2])) {
      v = 1;
      p = pc[1];
    } else {
      if (!vget(b, p[3])) {
        if (!vget(b, p[4]))
          v = 2;
        else
          v = 3 + vget(b, p[5]);
      } else if (!vget(b, p[6])) {
        if (!vget(b, p[7])) {
          v = 5 + vget(b, 159);
        } else {
          v = 7 + 2 * vget(b, 165);
          v += vget(b, 145);
        }
      } else {
        int b1 = vget(b, p[8]);
        int b0 = vget(b, p[9 + b1]);
        int cat = 2 * b1 + b0;
        v = 0;
        for (const uint8_t *t = kCat3456[cat]; *t; ++t) v += v + vget(b, *t);
        v += 3 + (8 << cat);
      }
      p = pc[2];
    }
    int s = vget(b, 128) ? -v : v;
    out[kZigzag[n]] = (int16_t)(s * dq[n > 0]);
  }
  return 16;
}

PD_INLINE uint8_t clip8(int v) {
  return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
}

#define MUL1(a) ((int)(((int64_t)(a) * 20091) >> 16) + (a))
#define MUL2(a) ((int)(((int64_t)(a) * 35468) >> 16))

static void idct_add(const int16_t *in, uint8_t *dst) {
  int C[16], *tmp = C;
  for (int i = 0; i < 4; i++) {
    int a = in[0] + in[8], b = in[0] - in[8];
    int c = MUL2(in[4]) - MUL1(in[12]);
    int d = MUL1(in[4]) + MUL2(in[12]);
    tmp[0] = a + d;
    tmp[1] = b + c;
    tmp[2] = b - c;
    tmp[3] = a - d;
    tmp += 4;
    in++;
  }
  tmp = C;
  for (int i = 0; i < 4; i++) {
    int dc = tmp[0] + 4;
    int a = dc + tmp[8], b = dc - tmp[8];
    int c = MUL2(tmp[4]) - MUL1(tmp[12]);
    int d = MUL1(tmp[4]) + MUL2(tmp[12]);
    dst[0] = clip8(dst[0] + ((a + d) >> 3));
    dst[1] = clip8(dst[1] + ((b + c) >> 3));
    dst[2] = clip8(dst[2] + ((b - c) >> 3));
    dst[3] = clip8(dst[3] + ((a - d) >> 3));
    tmp++;
    dst += BPS;
  }
}

static void iwht(const int16_t *in, int16_t *out) {
  int tmp[16];
  for (int i = 0; i < 4; i++) {
    int a0 = in[0 + i] + in[12 + i], a1 = in[4 + i] + in[8 + i];
    int a2 = in[4 + i] - in[8 + i], a3 = in[0 + i] - in[12 + i];
    tmp[0 + i] = a0 + a1;
    tmp[8 + i] = a0 - a1;
    tmp[4 + i] = a3 + a2;
    tmp[12 + i] = a3 - a2;
  }
  for (int i = 0; i < 4; i++) {
    int dc = tmp[0 + i * 4] + 3;
    int a0 = dc + tmp[3 + i * 4], a1 = tmp[1 + i * 4] + tmp[2 + i * 4];
    int a2 = tmp[1 + i * 4] - tmp[2 + i * 4], a3 = dc - tmp[3 + i * 4];
    out[0] = (int16_t)((a0 + a1) >> 3);
    out[16] = (int16_t)((a3 + a2) >> 3);
    out[32] = (int16_t)((a0 - a1) >> 3);
    out[48] = (int16_t)((a3 - a2) >> 3);
    out += 64;
  }
}

static void pred_big(uint8_t *dst, int size, int mode, int has_top,
                     int has_left) {
  const uint8_t *top = dst - BPS;
  int shift = size == 16 ? 4 : 3;
  if (mode == M_DC) {
    int dc = 128, st = 0, sl = 0;
    for (int i = 0; i < size; i++) {
      st += top[i];
      sl += dst[i * BPS - 1];
    }
    if (has_top && has_left)
      dc = (st + sl + size) >> (shift + 1);
    else if (has_top)
      dc = (st + (size >> 1)) >> shift;
    else if (has_left)
      dc = (sl + (size >> 1)) >> shift;
    for (int y = 0; y < size; y++) memset(dst + y * BPS, dc, (size_t)size);
  } else if (mode == M_VE) {
    for (int y = 0; y < size; y++) memcpy(dst + y * BPS, top, (size_t)size);
  } else if (mode == M_HE) {
    for (int y = 0; y < size; y++)
      memset(dst + y * BPS, dst[y * BPS - 1], (size_t)size);
  } else {
    int tl = top[-1];
    for (int y = 0; y < size; y++) {
      int l = dst[y * BPS - 1] - tl;
      for (int x = 0; x < size; x++) dst[y * BPS + x] = clip8(l + top[x]);
    }
  }
}

#define AVG3(a, b, c) ((uint8_t)(((a) + 2 * (b) + (c) + 2) >> 2))
#define AVG2(a, b) ((uint8_t)(((a) + (b) + 1) >> 1))
#define DST(x, y) dst[(x) + (y)*BPS]

static void pred4(uint8_t *dst, int mode) {
  const uint8_t *top = dst - BPS;
  const int X = top[-1], A = top[0], B = top[1], C = top[2], D = top[3];
  const int E = top[4], F = top[5], G = top[6], H = top[7];
  const int I = dst[-1], J = dst[BPS - 1], K = dst[2 * BPS - 1];
  const int L = dst[3 * BPS - 1];
  switch (mode) {
    case M_DC: {
      int dc = 4;
      for (int i = 0; i < 4; i++) dc += top[i] + dst[i * BPS - 1];
      dc >>= 3;
      for (int y = 0; y < 4; y++) memset(dst + y * BPS, dc, 4);
      break;
    }
    case M_TM:
      for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++)
          DST(x, y) = clip8(dst[y * BPS - 1] + top[x] - X);
      break;
    case M_VE: {
      uint8_t v[4] = {AVG3(X, A, B), AVG3(A, B, C), AVG3(B, C, D),
                      AVG3(C, D, E)};
      for (int y = 0; y < 4; y++) memcpy(dst + y * BPS, v, 4);
      break;
    }
    case M_HE:
      memset(dst, AVG3(X, I, J), 4);
      memset(dst + BPS, AVG3(I, J, K), 4);
      memset(dst + 2 * BPS, AVG3(J, K, L), 4);
      memset(dst + 3 * BPS, AVG3(K, L, L), 4);
      break;
    case M_RD:
      DST(0, 3) = AVG3(J, K, L);
      DST(1, 3) = DST(0, 2) = AVG3(I, J, K);
      DST(2, 3) = DST(1, 2) = DST(0, 1) = AVG3(X, I, J);
      DST(3, 3) = DST(2, 2) = DST(1, 1) = DST(0, 0) = AVG3(A, X, I);
      DST(3, 2) = DST(2, 1) = DST(1, 0) = AVG3(B, A, X);
      DST(3, 1) = DST(2, 0) = AVG3(C, B, A);
      DST(3, 0) = AVG3(D, C, B);
      break;
    case M_LD:
      DST(0, 0) = AVG3(A, B, C);
      DST(1, 0) = DST(0, 1) = AVG3(B, C, D);
      DST(2, 0) = DST(1, 1) = DST(0, 2) = AVG3(C, D, E);
      DST(3, 0) = DST(2, 1) = DST(1, 2) = DST(0, 3) = AVG3(D, E, F);
      DST(3, 1) = DST(2, 2) = DST(1, 3) = AVG3(E, F, G);
      DST(3, 2) = DST(2, 3) = AVG3(F, G, H);
      DST(3, 3) = AVG3(G, H, H);
      break;
    case M_VR:
      DST(0, 0) = DST(1, 2) = AVG2(X, A);
      DST(1, 0) = DST(2, 2) = AVG2(A, B);
      DST(2, 0) = DST(3, 2) = AVG2(B, C);
      DST(3, 0) = AVG2(C, D);
      DST(0, 3) = AVG3(K, J, I);
      DST(0, 2) = AVG3(J, I, X);
      DST(0, 1) = DST(1, 3) = AVG3(I, X, A);
      DST(1, 1) = DST(2, 3) = AVG3(X, A, B);
      DST(2, 1) = DST(3, 3) = AVG3(A, B, C);
      DST(3, 1) = AVG3(B, C, D);
      break;
    case M_VL:
      DST(0, 0) = AVG2(A, B);
      DST(1, 0) = DST(0, 2) = AVG2(B, C);
      DST(2, 0) = DST(1, 2) = AVG2(C, D);
      DST(3, 0) = DST(2, 2) = AVG2(D, E);
      DST(0, 1) = AVG3(A, B, C);
      DST(1, 1) = DST(0, 3) = AVG3(B, C, D);
      DST(2, 1) = DST(1, 3) = AVG3(C, D, E);
      DST(3, 1) = DST(2, 3) = AVG3(D, E, F);
      DST(3, 2) = AVG3(E, F, G);
      DST(3, 3) = AVG3(F, G, H);
      break;
    case M_HD:
      DST(0, 0) = DST(2, 1) = AVG2(I, X);
      DST(0, 1) = DST(2, 2) = AVG2(J, I);
      DST(0, 2) = DST(2, 3) = AVG2(K, J);
      DST(0, 3) = AVG2(L, K);
      DST(3, 0) = AVG3(A, B, C);
      DST(2, 0) = AVG3(X, A, B);
      DST(1, 0) = DST(3, 1) = AVG3(I, X, A);
      DST(1, 1) = DST(3, 2) = AVG3(J, I, X);
      DST(1, 2) = DST(3, 3) = AVG3(K, J, I);
      DST(1, 3) = AVG3(L, K, J);
      break;
    default: /* M_HU */
      DST(0, 0) = AVG2(I, J);
      DST(2, 0) = DST(0, 1) = AVG2(J, K);
      DST(2, 1) = DST(0, 2) = AVG2(K, L);
      DST(1, 0) = AVG3(I, J, K);
      DST(3, 0) = DST(1, 1) = AVG3(J, K, L);
      DST(3, 1) = DST(1, 2) = AVG3(K, L, L);
      DST(3, 2) = DST(2, 2) = DST(0, 3) = DST(1, 3) = DST(2, 3) = DST(3, 3) =
          (uint8_t)L;
      break;
  }
}

/* Loads the prediction borders of a macroblock exactly as libvpx does:
 * 127 above the frame, 129 left of it, top-right replicated at the edge. */
static void mb_borders(const uint8_t *Yp, const uint8_t *Up, const uint8_t *Vp,
                       size_t ys, size_t uvs, int mbx, int mby, int mbw,
                       uint8_t *y0, uint8_t *u0, uint8_t *v0) {
  if (mby > 0) {
    memcpy(y0 - BPS, Yp - ys, 16);
    memcpy(u0 - BPS, Up - uvs, 8);
    memcpy(v0 - BPS, Vp - uvs, 8);
    if (mbx > 0) {
      y0[-BPS - 1] = Yp[-(ptrdiff_t)ys - 1];
      u0[-BPS - 1] = Up[-(ptrdiff_t)uvs - 1];
      v0[-BPS - 1] = Vp[-(ptrdiff_t)uvs - 1];
    } else {
      y0[-BPS - 1] = u0[-BPS - 1] = v0[-BPS - 1] = 129;
    }
    if (mbx < mbw - 1)
      memcpy(y0 - BPS + 16, Yp - ys + 16, 4);
    else
      memset(y0 - BPS + 16, Yp[-(ptrdiff_t)ys + 15], 4);
  } else {
    memset(y0 - BPS - 1, 127, 21);
    memset(u0 - BPS - 1, 127, 9);
    memset(v0 - BPS - 1, 127, 9);
  }
  for (int j = 0; j < 16; j++)
    y0[j * BPS - 1] = mbx > 0 ? Yp[(ptrdiff_t)(j * ys) - 1] : 129;
  for (int j = 0; j < 8; j++) {
    u0[j * BPS - 1] = mbx > 0 ? Up[(ptrdiff_t)(j * uvs) - 1] : 129;
    v0[j * BPS - 1] = mbx > 0 ? Vp[(ptrdiff_t)(j * uvs) - 1] : 129;
  }
}

static int vp8_mb(vp8d *d, int mbx, int mby, vbr *tb) {
  vbr *br = &d->br;
  uint8_t *it = d->intra_t + 4 * mbx, *il = d->intra_l;
  int seg = 0, skip = 0, is4, ymode = 0, uvmode;
  uint8_t bm[16];
  if (d->update_map)
    seg = !vget(br, d->seg_prob[0]) ? vget(br, d->seg_prob[1])
                                     : 2 + vget(br, d->seg_prob[2]);
  if (d->use_skip) skip = vget(br, d->skip_p);
  is4 = !vget(br, 145);
  if (!is4) {
    ymode = vget(br, 156) ? (vget(br, 128) ? M_TM : M_HE)
                          : (vget(br, 163) ? M_VE : M_DC);
    memset(it, ymode, 4);
    memset(il, ymode, 4);
  } else {
    for (int y = 0; y < 4; y++) {
      int l = il[y];
      for (int x = 0; x < 4; x++) {
        const uint8_t *pr = kf_bmode_probs + (it[x] * 10 + l) * 9;
        int i = 0;
        while ((i = kBmodeTree[i + vget(br, pr[i >> 1])]) > 0) {
        }
        l = -i;
        it[x] = (uint8_t)l;
        bm[y * 4 + x] = (uint8_t)l;
      }
      il[y] = (uint8_t)l;
    }
  }
  uvmode = !vget(br, 142)   ? M_DC
           : !vget(br, 114) ? M_VE
           : vget(br, 183)  ? M_TM
                            : M_HE;

  int16_t coef[24 * 16];
  uint32_t nzbits = 0;
  uint8_t *tnz = d->nz_t + 9 * mbx, *lnz = d->nz_l;
  memset(coef, 0, sizeof(coef));
  if (!skip) {
    const int(*q)[2] = d->dq[seg];
    int first, type;
    if (!is4) {
      int16_t dc[16];
      memset(dc, 0, sizeof(dc));
      int ctx = tnz[8] + lnz[8];
      int nz = vp8_coeffs(tb, d->prob[1], ctx, q[1], 0, dc);
      tnz[8] = lnz[8] = nz > 0;
      if (nz > 1) {
        iwht(dc, coef);
      } else {
        int dc0 = (dc[0] + 3) >> 3;
        for (int i = 0; i < 256; i += 16) coef[i] = (int16_t)dc0;
      }
      first = 1;
      type = 0;
    } else {
      first = 0;
      type = 3;
    }
    for (int y = 0; y < 4; y++)
      for (int x = 0; x < 4; x++) {
        int16_t *c = coef + (y * 4 + x) * 16;
        int ctx = tnz[x] + lnz[y];
        int nz = vp8_coeffs(tb, d->prob[type], ctx, q[0], first, c);
        tnz[x] = lnz[y] = nz > first;
        if (nz > 1 || c[0]) nzbits |= 1u << (y * 4 + x);
      }
    for (int ch = 0; ch < 2; ch++)
      for (int y = 0; y < 2; y++)
        for (int x = 0; x < 2; x++) {
          int b = 16 + ch * 4 + y * 2 + x;
          int16_t *c = coef + b * 16;
          int ctx = tnz[4 + ch * 2 + x] + lnz[4 + ch * 2 + y];
          int nz = vp8_coeffs(tb, d->prob[2], ctx, q[2], 0, c);
          tnz[4 + ch * 2 + x] = lnz[4 + ch * 2 + y] = nz > 0;
          if (nz > 1 || c[0]) nzbits |= 1u << b;
        }
  } else {
    memset(tnz, 0, 8);
    memset(lnz, 0, 8);
    if (!is4) tnz[8] = lnz[8] = 0;
  }
  d->mbinfo[mby * d->mbw + mbx] =
      (uint8_t)(seg | (is4 << 2) | ((is4 || nzbits) << 3));

  uint8_t ybuf[17 * BPS], ubuf[9 * BPS], vbuf[9 * BPS];
  uint8_t *y0 = ybuf + BPS + 8, *u0 = ubuf + BPS + 8, *v0 = vbuf + BPS + 8;
  uint8_t *Yp = d->Y + (size_t)mby * 16 * d->ys + (size_t)mbx * 16;
  uint8_t *Up = d->U + (size_t)mby * 8 * d->uvs + (size_t)mbx * 8;
  uint8_t *Vp = d->V + (size_t)mby * 8 * d->uvs + (size_t)mbx * 8;
  mb_borders(Yp, Up, Vp, d->ys, d->uvs, mbx, mby, d->mbw, y0, u0, v0);
  if (!is4) {
    pred_big(y0, 16, ymode, mby > 0, mbx > 0);
    for (int n = 0; n < 16; n++)
      if (nzbits >> n & 1)
        idct_add(coef + n * 16, y0 + (n & 3) * 4 + (n >> 2) * 4 * BPS);
  } else {
    uint8_t *tr = y0 - BPS + 16;
    for (int k = 1; k < 4; k++) memcpy(tr + k * 4 * BPS, tr, 4);
    for (int n = 0; n < 16; n++) {
      uint8_t *dst = y0 + (n & 3) * 4 + (n >> 2) * 4 * BPS;
      pred4(dst, bm[n]);
      if (nzbits >> n & 1) idct_add(coef + n * 16, dst);
    }
  }
  pred_big(u0, 8, uvmode, mby > 0, mbx > 0);
  pred_big(v0, 8, uvmode, mby > 0, mbx > 0);
  for (int n = 0; n < 4; n++) {
    int off = (n & 1) * 4 + (n >> 1) * 4 * BPS;
    if (nzbits >> (16 + n) & 1) idct_add(coef + (16 + n) * 16, u0 + off);
    if (nzbits >> (20 + n) & 1) idct_add(coef + (20 + n) * 16, v0 + off);
  }
  for (int j = 0; j < 16; j++) memcpy(Yp + j * d->ys, y0 + j * BPS, 16);
  for (int j = 0; j < 8; j++) {
    memcpy(Up + j * d->uvs, u0 + j * BPS, 8);
    memcpy(Vp + j * d->uvs, v0 + j * BPS, 8);
  }
  return PD_OK;
}

/* ---- loop filter ---- */
PD_INLINE int sclip1(int v) { return v < -128 ? -128 : v > 127 ? 127 : v; }
PD_INLINE int sclip2(int v) { return v < -16 ? -16 : v > 15 ? 15 : v; }

PD_INLINE void lf_do2(uint8_t *p, ptrdiff_t s) {
  int p1 = p[-2 * s], p0 = p[-s], q0 = p[0], q1 = p[s];
  int a = 3 * (q0 - p0) + sclip1(p1 - q1);
  int a1 = sclip2((a + 4) >> 3), a2 = sclip2((a + 3) >> 3);
  p[-s] = clip8(p0 + a2);
  p[0] = clip8(q0 - a1);
}
PD_INLINE void lf_do4(uint8_t *p, ptrdiff_t s) {
  int p1 = p[-2 * s], p0 = p[-s], q0 = p[0], q1 = p[s];
  int a = 3 * (q0 - p0);
  int a1 = sclip2((a + 4) >> 3), a2 = sclip2((a + 3) >> 3);
  int a3 = (a1 + 1) >> 1;
  p[-2 * s] = clip8(p1 + a3);
  p[-s] = clip8(p0 + a2);
  p[0] = clip8(q0 - a1);
  p[s] = clip8(q1 - a3);
}
PD_INLINE void lf_do6(uint8_t *p, ptrdiff_t s) {
  int p2 = p[-3 * s], p1 = p[-2 * s], p0 = p[-s];
  int q0 = p[0], q1 = p[s], q2 = p[2 * s];
  int a = sclip1(3 * (q0 - p0) + sclip1(p1 - q1));
  int a1 = (27 * a + 63) >> 7, a2 = (18 * a + 63) >> 7, a3 = (9 * a + 63) >> 7;
  p[-3 * s] = clip8(p2 + a3);
  p[-2 * s] = clip8(p1 + a2);
  p[-s] = clip8(p0 + a1);
  p[0] = clip8(q0 - a1);
  p[s] = clip8(q1 - a2);
  p[2 * s] = clip8(q2 - a3);
}
PD_INLINE int lf_hev(const uint8_t *p, ptrdiff_t s, int t) {
  return abs(p[-2 * s] - p[-s]) > t || abs(p[s] - p[0]) > t;
}
PD_INLINE int lf_need(const uint8_t *p, ptrdiff_t s, int t) {
  return 4 * abs(p[-s] - p[0]) + abs(p[-2 * s] - p[s]) <= t;
}
PD_INLINE int lf_need2(const uint8_t *p, ptrdiff_t s, int t, int it) {
  int p3 = p[-4 * s], p2 = p[-3 * s], p1 = p[-2 * s], p0 = p[-s];
  int q0 = p[0], q1 = p[s], q2 = p[2 * s], q3 = p[3 * s];
  if (4 * abs(p0 - q0) + abs(p1 - q1) > t) return 0;
  return abs(p3 - p2) <= it && abs(p2 - p1) <= it && abs(p1 - p0) <= it &&
         abs(q3 - q2) <= it && abs(q2 - q1) <= it && abs(q1 - q0) <= it;
}

static void lf_simple(uint8_t *p, ptrdiff_t hs, ptrdiff_t vs, int thresh) {
  int t2 = 2 * thresh + 1;
  for (int i = 0; i < 16; i++, p += vs)
    if (lf_need(p, hs, t2)) lf_do2(p, hs);
}

static void lf_loop(uint8_t *p, ptrdiff_t hs, ptrdiff_t vs, int size,
                    int thresh, int it, int hev, int mbedge) {
  int t2 = 2 * thresh + 1;
  for (int i = 0; i < size; i++, p += vs) {
    if (!lf_need2(p, hs, t2, it)) continue;
    if (lf_hev(p, hs, hev))
      lf_do2(p, hs);
    else if (mbedge)
      lf_do6(p, hs);
    else
      lf_do4(p, hs);
  }
}

static void vp8_filter(vp8d *d) {
  const ptrdiff_t ys = (ptrdiff_t)d->ys, uvs = (ptrdiff_t)d->uvs;
  for (int mby = 0; mby < d->mbh; mby++)
    for (int mbx = 0; mbx < d->mbw; mbx++) {
      int info = d->mbinfo[mby * d->mbw + mbx];
      const vfstr *f = &d->fs[info & 3][(info >> 2) & 1];
      int inner = (info >> 3) & 1;
      int limit = f->limit, il = f->ilevel, hev = f->hev;
      if (!limit) continue;
      uint8_t *y = d->Y + (size_t)mby * 16 * d->ys + (size_t)mbx * 16;
      if (d->ftype == 1) {
        if (mbx > 0) lf_simple(y, 1, ys, limit + 4);
        if (inner)
          for (int k = 4; k < 16; k += 4) lf_simple(y + k, 1, ys, limit);
        if (mby > 0) lf_simple(y, ys, 1, limit + 4);
        if (inner)
          for (int k = 4; k < 16; k += 4) lf_simple(y + k * ys, ys, 1, limit);
      } else {
        uint8_t *u = d->U + (size_t)mby * 8 * d->uvs + (size_t)mbx * 8;
        uint8_t *v = d->V + (size_t)mby * 8 * d->uvs + (size_t)mbx * 8;
        if (mbx > 0) {
          lf_loop(y, 1, ys, 16, limit + 4, il, hev, 1);
          lf_loop(u, 1, uvs, 8, limit + 4, il, hev, 1);
          lf_loop(v, 1, uvs, 8, limit + 4, il, hev, 1);
        }
        if (inner) {
          for (int k = 4; k < 16; k += 4)
            lf_loop(y + k, 1, ys, 16, limit, il, hev, 0);
          lf_loop(u + 4, 1, uvs, 8, limit, il, hev, 0);
          lf_loop(v + 4, 1, uvs, 8, limit, il, hev, 0);
        }
        if (mby > 0) {
          lf_loop(y, ys, 1, 16, limit + 4, il, hev, 1);
          lf_loop(u, uvs, 1, 8, limit + 4, il, hev, 1);
          lf_loop(v, uvs, 1, 8, limit + 4, il, hev, 1);
        }
        if (inner) {
          for (int k = 4; k < 16; k += 4)
            lf_loop(y + k * ys, ys, 1, 16, limit, il, hev, 0);
          lf_loop(u + 4 * uvs, uvs, 1, 8, limit, il, hev, 0);
          lf_loop(v + 4 * uvs, uvs, 1, 8, limit, il, hev, 0);
        }
      }
    }
}

/* ---- YUV -> RGB (fancy upsampling) ---- */
PD_INLINE int mulhi(int v, int c) { return (v * c) >> 8; }
PD_INLINE uint8_t yclip(int v) {
  return (uint8_t)((v & ~16383) == 0 ? v >> 6 : v < 0 ? 0 : 255);
}
PD_INLINE void yuv_px(int y, int u, int v, uint8_t *o) {
  int yy = mulhi(y, 19077);
  o[0] = yclip(yy + mulhi(v, 26149) - 14234);
  o[1] = yclip(yy - mulhi(u, 6419) - mulhi(v, 13320) + 8708);
  o[2] = yclip(yy + mulhi(u, 33050) - 17685);
}

static void ups_pair(const uint8_t *ty, const uint8_t *by, const uint8_t *tu,
                     const uint8_t *tv, const uint8_t *cu, const uint8_t *cv,
                     uint8_t *td, uint8_t *bd, int len, int ch) {
  int last = (len - 1) >> 1;
  int tlu = tu[0], tlv = tv[0], lu = cu[0], lv = cv[0];
  yuv_px(ty[0], (3 * tlu + lu + 2) >> 2, (3 * tlv + lv + 2) >> 2, td);
  if (by) yuv_px(by[0], (3 * lu + tlu + 2) >> 2, (3 * lv + tlv + 2) >> 2, bd);
  for (int x = 1; x <= last; x++) {
    int tU = tu[x], tV = tv[x], U = cu[x], V = cv[x];
    int au = tlu + tU + lu + U + 8, av = tlv + tV + lv + V + 8;
    int d12u = (au + 2 * (tU + lu)) >> 3, d03u = (au + 2 * (tlu + U)) >> 3;
    int d12v = (av + 2 * (tV + lv)) >> 3, d03v = (av + 2 * (tlv + V)) >> 3;
    yuv_px(ty[2 * x - 1], (d12u + tlu) >> 1, (d12v + tlv) >> 1,
           td + (2 * x - 1) * ch);
    yuv_px(ty[2 * x], (d03u + tU) >> 1, (d03v + tV) >> 1, td + 2 * x * ch);
    if (by) {
      yuv_px(by[2 * x - 1], (d03u + lu) >> 1, (d03v + lv) >> 1,
             bd + (2 * x - 1) * ch);
      yuv_px(by[2 * x], (d12u + U) >> 1, (d12v + V) >> 1, bd + 2 * x * ch);
    }
    tlu = tU;
    tlv = tV;
    lu = U;
    lv = V;
  }
  if (!(len & 1)) {
    yuv_px(ty[len - 1], (3 * tlu + lu + 2) >> 2, (3 * tlv + lv + 2) >> 2,
           td + (len - 1) * ch);
    if (by)
      yuv_px(by[len - 1], (3 * lu + tlu + 2) >> 2, (3 * lv + tlv + 2) >> 2,
             bd + (len - 1) * ch);
  }
}

static void vp8_to_rgb(const vp8d *d, uint8_t *out, int ch) {
  const int w = d->w, h = d->h;
  const size_t os = (size_t)w * ch;
  const uint8_t *Y = d->Y, *U = d->U, *V = d->V;
  ups_pair(Y, NULL, U, V, U, V, out, NULL, w, ch);
  int y = 0;
  for (; y + 2 < h; y += 2) {
    const uint8_t *tu = U + (size_t)(y >> 1) * d->uvs;
    const uint8_t *tv = V + (size_t)(y >> 1) * d->uvs;
    ups_pair(Y + (size_t)(y + 1) * d->ys, Y + (size_t)(y + 2) * d->ys, tu, tv,
             tu + d->uvs, tv + d->uvs, out + (size_t)(y + 1) * os,
             out + (size_t)(y + 2) * os, w, ch);
  }
  if (!(h & 1) && h > 1) {
    const uint8_t *cu = U + (size_t)(y >> 1) * d->uvs;
    const uint8_t *cv = V + (size_t)(y >> 1) * d->uvs;
    ups_pair(Y + (size_t)(y + 1) * d->ys, NULL, cu, cv, cu, cv,
             out + (size_t)(y + 1) * os, NULL, w, ch);
  }
}

static void vp8_free(vp8d *d) {
  free(d->Y);
  free(d->U);
  free(d->V);
  free(d->intra_t);
  free(d->nz_t);
  free(d->mbinfo);
}

/* Decodes a VP8 key frame into planes held by d. */
static int vp8_decode(vp8d *d, const uint8_t *buf, size_t n) {
  memset(d, 0, sizeof(*d));
  int err = vp8_parse_header(d, buf, n);
  if (err) return err;
  if ((uint64_t)d->w * d->h > PD_MAX_PIXELS) return PD_ERR_LIMIT;
  d->ys = (size_t)d->mbw * 16;
  d->uvs = (size_t)d->mbw * 8;
  d->Y = (uint8_t *)malloc(d->ys * d->mbh * 16);
  d->U = (uint8_t *)malloc(d->uvs * d->mbh * 8);
  d->V = (uint8_t *)malloc(d->uvs * d->mbh * 8);
  d->intra_t = (uint8_t *)malloc((size_t)d->mbw * 4);
  d->nz_t = (uint8_t *)calloc((size_t)d->mbw, 9);
  d->mbinfo = (uint8_t *)malloc((size_t)d->mbw * d->mbh);
  if (!d->Y || !d->U || !d->V || !d->intra_t || !d->nz_t || !d->mbinfo)
    return PD_ERR_NOMEM;
  memset(d->intra_t, M_DC, (size_t)d->mbw * 4);
  for (int mby = 0; mby < d->mbh; mby++) {
    vbr *tb = &d->parts[mby & (d->nparts - 1)];
    memset(d->intra_l, M_DC, 4);
    memset(d->nz_l, 0, 9);
    for (int mbx = 0; mbx < d->mbw; mbx++) {
      vp8_mb(d, mbx, mby, tb);
      if (tb->eof) return PD_ERR_CORRUPT;
    }
    if (d->br.eof) return PD_ERR_CORRUPT;
  }
  if (d->ftype) vp8_filter(d);
  return PD_OK;
}

/* ---- ALPH ---- */

static int alph_decode(const uint8_t *a, size_t n, uint32_t w, uint32_t h,
                       uint8_t *out) {
  if (n < 1) return PD_ERR_CORRUPT;
  int method = a[0] & 3, filter = (a[0] >> 2) & 3, pre = (a[0] >> 4) & 3;
  if (method > 1 || pre > 1 || (a[0] >> 6)) return PD_ERR_CORRUPT;
  size_t np = (size_t)w * h;
  if (method == 0) {
    if (n - 1 < np) return PD_ERR_CORRUPT;
    memcpy(out, a + 1, np);
  } else {
    uint32_t *argb;
    int err = l_decode_body(a + 1, n - 1, w, h, 0, &argb);
    if (err) return err;
    for (size_t i = 0; i < np; i++) out[i] = (uint8_t)(argb[i] >> 8);
    free(argb);
  }
  if (filter) {
    for (uint32_t y = 0; y < h; y++) {
      uint8_t *row = out + (size_t)y * w;
      const uint8_t *prev = y ? row - w : NULL;
      if (!prev || filter == 1) {
        int pred = prev ? prev[0] : 0;
        for (uint32_t x = 0; x < w; x++) {
          row[x] = (uint8_t)(row[x] + pred);
          pred = row[x];
        }
      } else if (filter == 2) {
        for (uint32_t x = 0; x < w; x++) row[x] = (uint8_t)(row[x] + prev[x]);
      } else {
        int top = prev[0], tl = top, left = top;
        for (uint32_t x = 0; x < w; x++) {
          top = prev[x];
          left = (uint8_t)(row[x] + clip255(left + top - tl));
          tl = top;
          row[x] = (uint8_t)left;
        }
      }
    }
  }
  return PD_OK;
}

/* ---- RIFF container ---- */

static int argb_to_image(const uint32_t *argb, uint32_t w, uint32_t h,
                         pd_image *out) {
  size_t np = (size_t)w * h;
  int alpha = 0;
  for (size_t i = 0; i < np; i++)
    if ((argb[i] >> 24) != 255) {
      alpha = 1;
      break;
    }
  int err = pd_image_alloc(out, w, h, alpha ? 4 : 3, 8);
  if (err) return err;
  uint8_t *o = out->pixels;
  for (size_t i = 0; i < np; i++) {
    uint32_t c = argb[i];
    *o++ = (uint8_t)(c >> 16);
    *o++ = (uint8_t)(c >> 8);
    *o++ = (uint8_t)c;
    if (alpha) *o++ = (uint8_t)(c >> 24);
  }
  return PD_OK;
}

static int decode_frame(const uint8_t *img, size_t n, int lossless,
                        const uint8_t *alph, size_t alen, uint32_t *ow,
                        uint32_t *oh, uint32_t **out) {
  int err;
  if (lossless) {
    uint32_t w, h;
    int ah;
    if ((err = vp8l_header(img, n, &w, &h, &ah))) return err;
    if ((uint64_t)w * h > PD_MAX_PIXELS) return PD_ERR_LIMIT;
    if ((err = l_decode_body(img, n, w, h, 1, out))) return err;
    *ow = w;
    *oh = h;
    return PD_OK;
  }
  vp8d d;
  err = vp8_decode(&d, img, n);
  if (err) {
    vp8_free(&d);
    return err;
  }
  uint32_t w = (uint32_t)d.w, h = (uint32_t)d.h;
  size_t np = (size_t)w * h;
  uint8_t *rgb = (uint8_t *)malloc(np * 3);
  uint8_t *a = alph ? (uint8_t *)malloc(np) : NULL;
  uint32_t *argb = (uint32_t *)malloc(np * 4);
  if (!rgb || !argb || (alph && !a)) {
    err = PD_ERR_NOMEM;
    goto fail;
  }
  vp8_to_rgb(&d, rgb, 3);
  if (alph && (err = alph_decode(alph, alen, w, h, a))) goto fail;
  for (size_t i = 0; i < np; i++)
    argb[i] = (uint32_t)(a ? a[i] : 255) << 24 | (uint32_t)rgb[3 * i] << 16 |
              (uint32_t)rgb[3 * i + 1] << 8 | rgb[3 * i + 2];
  free(rgb);
  free(a);
  vp8_free(&d);
  *out = argb;
  *ow = w;
  *oh = h;
  return PD_OK;
fail:
  free(rgb);
  free(a);
  free(argb);
  vp8_free(&d);
  return err;
}

typedef struct {
  const uint8_t *img, *alph, *icc;
  size_t ilen, alen, icclen;
  int lossless;
} frame_refs;

static int scan_frame(const uint8_t *p, const uint8_t *end, frame_refs *f) {
  while (end - p >= 8) {
    uint32_t sz = pd_rd_le32(p + 4);
    const uint8_t *data = p + 8;
    if (sz > (size_t)(end - data)) return PD_ERR_CORRUPT;
    if (!memcmp(p, "ALPH", 4)) {
      if (!f->alph) {
        f->alph = data;
        f->alen = sz;
      }
    } else if (!memcmp(p, "VP8 ", 4) || !memcmp(p, "VP8L", 4)) {
      f->img = data;
      f->ilen = sz;
      f->lossless = p[3] == 'L';
      return PD_OK;
    }
    size_t adv = 8 + (size_t)sz + (sz & 1);
    if (adv > (size_t)(end - p)) break;
    p += adv;
  }
  return PD_ERR_CORRUPT;
}

int pd_webp_decode(const uint8_t *d, size_t n, pd_image *out) {
  memset(out, 0, sizeof(*out));
  if (n < 20 || memcmp(d, "RIFF", 4) || memcmp(d + 8, "WEBP", 4))
    return PD_ERR_CORRUPT;
  uint32_t rsz = pd_rd_le32(d + 4);
  if (rsz < 12) return PD_ERR_CORRUPT;
  const uint8_t *end = d + ((size_t)rsz + 8 < n ? (size_t)rsz + 8 : n);
  const uint8_t *p = d + 12;
  frame_refs f;
  memset(&f, 0, sizeof(f));
  uint32_t cw = 0, ch = 0, fx = 0, fy = 0;
  int anim = 0, err;
  if (!memcmp(p, "VP8X", 4)) {
    uint32_t sz = pd_rd_le32(p + 4);
    if (sz < 10 || sz > (size_t)(end - p - 8)) return PD_ERR_CORRUPT;
    const uint8_t *x = p + 8;
    anim = (x[0] >> 1) & 1;
    cw = (x[4] | (uint32_t)x[5] << 8 | (uint32_t)x[6] << 16) + 1;
    ch = (x[7] | (uint32_t)x[8] << 8 | (uint32_t)x[9] << 16) + 1;
    if ((uint64_t)cw * ch > PD_MAX_PIXELS || cw > PD_MAX_DIM ||
        ch > PD_MAX_DIM)
      return PD_ERR_LIMIT;
    p += 8 + (size_t)sz + (sz & 1);
    while (end - p >= 8) {
      uint32_t csz = pd_rd_le32(p + 4);
      const uint8_t *data = p + 8;
      if (csz > (size_t)(end - data)) return PD_ERR_CORRUPT;
      if (!memcmp(p, "ICCP", 4)) {
        if (!f.icc) {
          f.icc = data;
          f.icclen = csz;
        }
      } else if (anim && !memcmp(p, "ANMF", 4)) {
        if (csz < 16) return PD_ERR_CORRUPT;
        fx = 2 * (data[0] | (uint32_t)data[1] << 8 | (uint32_t)data[2] << 16);
        fy = 2 * (data[3] | (uint32_t)data[4] << 8 | (uint32_t)data[5] << 16);
        if ((err = scan_frame(data + 16, data + csz, &f))) return err;
        break;
      } else if (!anim && (!memcmp(p, "ALPH", 4) || !memcmp(p, "VP8 ", 4) ||
                           !memcmp(p, "VP8L", 4))) {
        if ((err = scan_frame(p, end, &f))) return err;
        break;
      }
      size_t adv = 8 + (size_t)csz + (csz & 1);
      if (adv > (size_t)(end - p)) break;
      p += adv;
    }
    if (!f.img) return PD_ERR_CORRUPT;
  } else {
    if ((err = scan_frame(p, end, &f))) return err;
    f.alph = NULL;
  }
  if (f.lossless) f.alph = NULL;
  uint32_t w, h, *argb;
  err = decode_frame(f.img, f.ilen, f.lossless, f.alph, f.alen, &w, &h, &argb);
  if (err) return err;
  if (cw && !anim && (cw != w || ch != h)) {
    free(argb);
    return PD_ERR_CORRUPT;
  }
  if (anim) {
    if ((uint64_t)fx + w > cw || (uint64_t)fy + h > ch) {
      free(argb);
      return PD_ERR_CORRUPT;
    }
    uint32_t *canvas = (uint32_t *)calloc((size_t)cw * ch, 4);
    if (!canvas) {
      free(argb);
      return PD_ERR_NOMEM;
    }
    for (uint32_t y = 0; y < h; y++)
      memcpy(canvas + (size_t)(fy + y) * cw + fx, argb + (size_t)y * w,
             (size_t)w * 4);
    free(argb);
    argb = canvas;
    w = cw;
    h = ch;
  }
  err = argb_to_image(argb, w, h, out);
  free(argb);
  if (!err && f.icc && f.icclen) err = pd_image_set_icc(out, f.icc, f.icclen);
  if (err) pd_image_free(out);
  return err;
}

/* Non-premultiplied src-over, rounded; exact at alpha 0 and 255. */
static uint32_t blend_px(uint32_t src, uint32_t dst) {
  uint32_t sa = src >> 24, da = dst >> 24;
  if (sa == 255 || !da) return sa ? src : 0;
  if (!sa) return dst;
  uint32_t dfa = da * (255 - sa), a255 = sa * 255 + dfa;
  uint32_t out = ((a255 + 127) / 255) << 24;
  for (int sh = 0; sh < 24; sh += 8) {
    uint32_t c = ((src >> sh & 255) * sa * 255 + (dst >> sh & 255) * dfa +
                  a255 / 2) / a255;
    out |= c << sh;
  }
  return out;
}

static void argb_to_rgba(const uint32_t *argb, size_t np, uint8_t *o) {
  for (size_t i = 0; i < np; i++) {
    uint32_t c = argb[i];
    o[0] = (uint8_t)(c >> 16);
    o[1] = (uint8_t)(c >> 8);
    o[2] = (uint8_t)c;
    o[3] = (uint8_t)(c >> 24);
    o += 4;
  }
}

/* Canvas starts transparent, as in libwebp's WebPAnimDecoder. */
static int webp_frames(const uint8_t *p, const uint8_t *end, uint32_t cw,
                       uint32_t ch, pd_anim *a) {
  uint32_t *canvas = (uint32_t *)calloc((size_t)cw * ch, 4);
  uint8_t *rgba = (uint8_t *)malloc((size_t)cw * ch * 4);
  if (!canvas || !rgba) {
    free(canvas);
    free(rgba);
    return PD_ERR_NOMEM;
  }
  a->width = cw;
  a->height = ch;
  a->loop = 0;
  uint32_t px = 0, py = 0, pw = 0, ph = 0;
  int pdispose = 0, err = PD_OK;
  while (end - p >= 8) {
    uint32_t csz = pd_rd_le32(p + 4);
    const uint8_t *data = p + 8;
    if (csz > (size_t)(end - data)) break;
    if (!memcmp(p, "ANIM", 4) && csz >= 6) {
      a->loop = pd_rd_le16(data + 4);
    } else if (!memcmp(p, "ANMF", 4)) {
      if (csz < 16) break;
      uint32_t fx = 2 * (data[0] | (uint32_t)data[1] << 8 |
                         (uint32_t)data[2] << 16);
      uint32_t fy = 2 * (data[3] | (uint32_t)data[4] << 8 |
                         (uint32_t)data[5] << 16);
      uint32_t fw = 1 + (data[6] | (uint32_t)data[7] << 8 |
                         (uint32_t)data[8] << 16);
      uint32_t fh = 1 + (data[9] | (uint32_t)data[10] << 8 |
                         (uint32_t)data[11] << 16);
      uint32_t dur = data[12] | (uint32_t)data[13] << 8 |
                     (uint32_t)data[14] << 16;
      int noblend = (data[15] >> 1) & 1, dispose = data[15] & 1;
      if ((uint64_t)fx + fw > cw || (uint64_t)fy + fh > ch) break;
      frame_refs f;
      memset(&f, 0, sizeof(f));
      if (scan_frame(data + 16, data + csz, &f)) break;
      if (f.lossless) f.alph = NULL;
      uint32_t w, h, *argb;
      int e = decode_frame(f.img, f.ilen, f.lossless, f.alph, f.alen, &w, &h,
                           &argb);
      if (e == PD_ERR_NOMEM) {
        err = e;
        break;
      }
      if (e) break;
      if (w != fw || h != fh) {
        free(argb);
        break;
      }
      if (pdispose)
        for (uint32_t y = 0; y < ph; y++)
          memset(canvas + (size_t)(py + y) * cw + px, 0, (size_t)pw * 4);
      for (uint32_t y = 0; y < h; y++) {
        uint32_t *dst = canvas + (size_t)(fy + y) * cw + fx;
        const uint32_t *src = argb + (size_t)y * w;
        if (noblend)
          memcpy(dst, src, (size_t)w * 4);
        else
          for (uint32_t x = 0; x < w; x++) dst[x] = blend_px(src[x], dst[x]);
      }
      free(argb);
      argb_to_rgba(canvas, (size_t)cw * ch, rgba);
      if ((err = pd_anim_push(a, rgba, dur))) break;
      px = fx;
      py = fy;
      pw = fw;
      ph = fh;
      pdispose = dispose;
    }
    size_t adv = 8 + (size_t)csz + (csz & 1);
    if (adv > (size_t)(end - p)) break;
    p += adv;
  }
  free(canvas);
  free(rgba);
  if (!err && !a->count) err = PD_ERR_CORRUPT;
  return err;
}

int pd_webp_decode_anim(const uint8_t *d, size_t n, pd_anim *out) {
  memset(out, 0, sizeof(*out));
  if (n < 30 || memcmp(d, "RIFF", 4) || memcmp(d + 8, "WEBP", 4) ||
      memcmp(d + 12, "VP8X", 4) || !((d[20] >> 1) & 1)) {
    pd_image img;
    int err = pd_webp_decode(d, n, &img);
    return err ? err : pd_anim_from_image(out, &img);
  }
  uint32_t rsz = pd_rd_le32(d + 4);
  const uint8_t *end = d + ((size_t)rsz + 8 < n ? (size_t)rsz + 8 : n);
  const uint8_t *x = d + 20;
  uint32_t xsz = pd_rd_le32(d + 16);
  if (xsz < 10 || rsz < 12 || xsz > (size_t)(end - x)) return PD_ERR_CORRUPT;
  uint32_t cw = (x[4] | (uint32_t)x[5] << 8 | (uint32_t)x[6] << 16) + 1;
  uint32_t ch = (x[7] | (uint32_t)x[8] << 8 | (uint32_t)x[9] << 16) + 1;
  if ((uint64_t)cw * ch > PD_MAX_PIXELS || cw > PD_MAX_DIM || ch > PD_MAX_DIM)
    return PD_ERR_LIMIT;
  const uint8_t *p = x + xsz + (xsz & 1);
  const uint8_t *icc = NULL;
  size_t icclen = 0;
  for (const uint8_t *q = p; end - q >= 8;) {
    uint32_t csz = pd_rd_le32(q + 4);
    if (csz > (size_t)(end - q - 8)) break;
    if (!memcmp(q, "ICCP", 4)) {
      icc = q + 8;
      icclen = csz;
      break;
    }
    q += 8 + (size_t)csz + (csz & 1);
  }
  int err = webp_frames(p, end, cw, ch, out);
  if (!err && icc && icclen) {
    out->icc = (uint8_t *)malloc(icclen);
    if (!out->icc) err = PD_ERR_NOMEM;
    else {
      memcpy(out->icc, icc, icclen);
      out->icc_len = icclen;
    }
  }
  if (err) pd_anim_free(out);
  return err;
}

/* ---- VP8L encoder: entropy coding infrastructure ---- */

#define LOGN 4096
#define GMAX (GREEN_BASE + (1 << MAX_CACHE_BITS))
#define MAX_LEN 4096
#define MAX_DIST ((1u << 20) - 120)

static float g_log2[LOGN], g_xlog[LOGN];
static uint8_t g_lsym[MAX_LEN + 1], g_lext[MAX_LEN + 1];
static uint8_t g_plane[128];
static pthread_once_t g_once = PTHREAD_ONCE_INIT;

PD_INLINE int bsr32(uint32_t v) {
#if defined(__GNUC__) || defined(__clang__)
  return 31 - __builtin_clz(v);
#else
  int r = 0;
  while (v >>= 1) r++;
  return r;
#endif
}

PD_INLINE void prefix_enc(uint32_t v, int *sym, int *eb, uint32_t *extra) {
  uint32_t d = v - 1;
  if (d < 4) {
    *sym = (int)d;
    *eb = 0;
    *extra = 0;
    return;
  }
  int hb = bsr32(d);
  int s = (int)(d >> (hb - 1)) & 1;
  *sym = 2 * hb + s;
  *eb = hb - 1;
  *extra = d & ((1u << (hb - 1)) - 1);
}

static void init_tabs(void) {
  g_log2[0] = 0;
  g_xlog[0] = 0;
  for (int i = 1; i < LOGN; i++) {
    double l = pd_log2((double)i);
    g_log2[i] = (float)l;
    g_xlog[i] = (float)(i * l);
  }
  for (int l = 1; l <= MAX_LEN; l++) {
    int s, eb;
    uint32_t ex;
    prefix_enc((uint32_t)l, &s, &eb, &ex);
    g_lsym[l] = (uint8_t)s;
    g_lext[l] = (uint8_t)eb;
  }
  memset(g_plane, 0, sizeof(g_plane));
  for (int k = 0; k < 120; k++) {
    int dx = kDistMap[k][0], dy = kDistMap[k][1];
    g_plane[dy * 16 + 8 - dx] = (uint8_t)(k + 1);
  }
}

PD_INLINE float flog2(uint32_t v) {
  return v < LOGN ? g_log2[v] : (float)pd_log2((double)v);
}
PD_INLINE float fxlog(uint32_t v) {
  return v < LOGN ? g_xlog[v] : (float)(v * pd_log2((double)v));
}

static uint32_t plane_dist(uint32_t code, uint32_t xs) {
  if (code > 120) return code - 120;
  int64_t d = kDistMap[code - 1][0] + (int64_t)kDistMap[code - 1][1] * xs;
  return d >= 1 ? (uint32_t)d : 1;
}

static uint32_t dist_to_code(uint32_t d, uint32_t xs) {
  uint32_t dy = d / xs, dx = d - dy * xs, best = d + 120;
  if (dx <= 8 && dy < 8) {
    uint32_t c = g_plane[dy * 16 + 8 - dx];
    if (c && plane_dist(c, xs) == d && c < best) best = c;
  }
  if (xs - dx <= 7 && dy + 1 < 8) {
    uint32_t c = g_plane[(dy + 1) * 16 + 8 + (xs - dx)];
    if (c && plane_dist(c, xs) == d && c < best) best = c;
  }
  return best;
}

/* ---- bit writer (counts only when b == NULL) ---- */
typedef struct {
  pd_buf *b;
  uint64_t acc;
  int n, err;
  size_t bits;
} bw_t;

PD_INLINE void bw_put(bw_t *w, uint32_t v, int nb) {
  w->bits += (size_t)nb;
  if (!w->b) return;
  w->acc |= (uint64_t)v << w->n;
  w->n += nb;
  if (w->n >= 32) {
    uint8_t t[4] = {(uint8_t)w->acc, (uint8_t)(w->acc >> 8),
                    (uint8_t)(w->acc >> 16), (uint8_t)(w->acc >> 24)};
    if (pd_buf_put(w->b, t, 4)) w->err = 1;
    w->acc >>= 32;
    w->n -= 32;
  }
}

static void bw_flush(bw_t *w) {
  if (!w->b) return;
  while (w->n > 0) {
    if (pd_buf_u8(w->b, (uint8_t)w->acc)) w->err = 1;
    w->acc >>= 8;
    w->n -= 8;
  }
  w->n = 0;
  w->acc = 0;
}

/* ---- histograms: flat [green(gn) | red | blue | alpha | dist] ---- */
#define HSIZE(gn) ((gn) + 808)
#define H_R(gn) (gn)
#define H_B(gn) ((gn) + 256)
#define H_A(gn) ((gn) + 512)
#define H_D(gn) ((gn) + 768)

typedef struct {
  uint32_t v;
  uint16_t len;
  uint16_t kind;
} tok;

enum { T_LIT = 0, T_CACHE = 1, T_COPY = 2 };

PD_INLINE int dist_sym(uint32_t code, int *eb, uint32_t *ex) {
  int s;
  prefix_enc(code, &s, eb, ex);
  return s;
}

PD_INLINE void histo_add(uint32_t *h, int gn, const tok *t) {
  if (t->kind == T_LIT) {
    uint32_t v = t->v;
    h[(v >> 8) & 255]++;
    h[H_R(gn) + ((v >> 16) & 255)]++;
    h[H_B(gn) + (v & 255)]++;
    h[H_A(gn) + (v >> 24)]++;
  } else if (t->kind == T_CACHE) {
    h[GREEN_BASE + t->v]++;
  } else {
    int eb;
    uint32_t ex;
    h[256 + g_lsym[t->len]]++;
    h[H_D(gn) + dist_sym(t->v, &eb, &ex)]++;
  }
}

/* Shannon bits plus a rough estimate of the code-length header. */
static float cnt_cost(const uint32_t *c, int n) {
  uint32_t tot = 0;
  float s = 0;
  int nz = 0, last = -1, s0 = -1;
  for (int i = 0; i < n; i++)
    if (c[i]) {
      tot += c[i];
      s += fxlog(c[i]);
      nz++;
      if (s0 < 0) s0 = i;
      last = i;
    }
  if (nz <= 1) return s0 < 256 ? 4.f : 20.f;
  if (nz == 2 && last < 256) return (float)tot + 20.f;
  float bits = fxlog(tot) - s;
  {
    uint32_t mx = 0;
    for (int i = 0; i <= last; i++)
      if (c[i] > mx) mx = c[i];
    float mix = nz == 2 ? 0.99f : nz == 3 ? 0.95f : nz == 4 ? 0.7f : 0.627f;
    float lim = mix * (2.f * (float)tot - (float)mx) + (1.f - mix) * bits;
    if (bits < lim) bits = lim;
  }
  float hdr = 30.f, ltot = flog2(tot);
  int zrun = 0, prevl = -1, rep = 0;
  for (int i = 0; i <= last; i++) {
    if (!c[i]) {
      zrun++;
      continue;
    }
    if (zrun) {
      hdr += zrun < 3 ? 2.5f * (float)zrun : zrun <= 10 ? 6.f : 9.f;
      zrun = 0;
    }
    int l = (int)(ltot - flog2(c[i]) + 0.5f);
    l = l < 1 ? 1 : l > 15 ? 15 : l;
    if (l == prevl && rep < 6) {
      rep++;
      hdr += rep >= 3 ? (rep == 3 ? 1.5f : 0.3f) : 3.f;
    } else {
      rep = 1;
      hdr += 3.2f;
    }
    prevl = l;
  }
  return bits + hdr;
}

static float histo_cost(const uint32_t *h, int gn) {
  return cnt_cost(h, gn) + cnt_cost(h + H_R(gn), 256) +
         cnt_cost(h + H_B(gn), 256) + cnt_cost(h + H_A(gn), 256) +
         cnt_cost(h + H_D(gn), NUM_DIST_CODES);
}

/* ---- length-limited Huffman (package-merge) ---- */
typedef struct {
  uint64_t w;
  int32_t l, r;
} pmnode;

static void pm_count(pmnode *const *lv, int k, int idx, uint8_t *len,
                     const int *sym) {
  const pmnode *nd = &lv[k][idx];
  if (nd->r < 0) {
    len[sym[nd->l]]++;
    return;
  }
  pm_count(lv, k - 1, nd->l, len, sym);
  pm_count(lv, k - 1, nd->r, len, sym);
}

static int cmp_u64(const void *a, const void *b) {
  uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
  return x < y ? -1 : x > y;
}

/* Optimal code lengths limited to maxlen; returns 0 or PD_ERR_NOMEM. */
static int huff_lengths(const uint32_t *cnt, int n, int maxlen,
                        uint8_t *len) {
  memset(len, 0, (size_t)n);
  int m = 0;
  for (int i = 0; i < n; i++) m += cnt[i] != 0;
  if (m == 0) return PD_OK;
  if (m <= 2) {
    for (int i = 0; i < n; i++)
      if (cnt[i]) len[i] = 1;
    return PD_OK;
  }
  uint64_t *keys = (uint64_t *)malloc(sizeof(uint64_t) * (size_t)m);
  int *sym = (int *)malloc(sizeof(int) * (size_t)m);
  pmnode *pool = (pmnode *)malloc(sizeof(pmnode) * (size_t)maxlen * 2 * m);
  if (!keys || !sym || !pool) {
    free(keys);
    free(sym);
    free(pool);
    return PD_ERR_NOMEM;
  }
  for (int i = 0, k = 0; i < n; i++)
    if (cnt[i]) keys[k++] = (uint64_t)cnt[i] << 12 | (uint64_t)i;
  qsort(keys, (size_t)m, sizeof(uint64_t), cmp_u64);
  pmnode *lv[16];
  int lvn[16];
  for (int i = 0; i < m; i++) sym[i] = (int)(keys[i] & 4095);
  lv[0] = pool;
  for (int i = 0; i < m; i++) {
    lv[0][i].w = keys[i] >> 12;
    lv[0][i].l = i;
    lv[0][i].r = -1;
  }
  lvn[0] = m;
  const int cap = 2 * m - 2;
  for (int k = 1; k < maxlen; k++) {
    lv[k] = pool + (size_t)k * 2 * m;
    const pmnode *pv = lv[k - 1];
    int np = lvn[k - 1] / 2, i = 0, j = 0, o = 0;
    while (o < cap && (i < m || j < np)) {
      uint64_t pw = j < np ? pv[2 * j].w + pv[2 * j + 1].w : UINT64_MAX;
      if (i < m && lv[0][i].w <= pw) {
        lv[k][o] = lv[0][i];
        i++;
      } else {
        lv[k][o].w = pw;
        lv[k][o].l = 2 * j;
        lv[k][o].r = 2 * j + 1;
        j++;
      }
      o++;
    }
    lvn[k] = o;
  }
  int take = lvn[maxlen - 1] < cap ? lvn[maxlen - 1] : cap;
  for (int i = 0; i < take; i++) pm_count(lv, maxlen - 1, i, len, sym);
  free(keys);
  free(sym);
  free(pool);
  return PD_OK;
}

/* Data bits under a real length-limited Huffman code plus header estimate. */
static float cnt_cost_exact(const uint32_t *c, int n) {
  uint8_t len[GMAX];
  int nz = 0;
  for (int i = 0; i < n; i++) nz += c[i] != 0;
  if (nz <= 2 || huff_lengths(c, n, 15, len)) return cnt_cost(c, n);
  float bits = 0, hdr = 30.f;
  int prevl = -1, rep = 0, zrun = 0;
  for (int i = 0; i < n; i++) {
    if (!c[i]) {
      zrun++;
      continue;
    }
    bits += (float)c[i] * (float)len[i];
    if (zrun) {
      hdr += zrun < 3 ? 2.5f * (float)zrun : zrun <= 10 ? 6.f : 9.f;
      zrun = 0;
    }
    if (len[i] == prevl && rep < 6) {
      rep++;
      hdr += rep >= 3 ? (rep == 3 ? 1.5f : 0.3f) : 3.f;
    } else {
      rep = 1;
      hdr += 3.2f;
    }
    prevl = len[i];
  }
  return bits + hdr;
}

static float histo_cost_exact(const uint32_t *h, int gn) {
  return cnt_cost_exact(h, gn) + cnt_cost_exact(h + H_R(gn), 256) +
         cnt_cost_exact(h + H_B(gn), 256) + cnt_cost_exact(h + H_A(gn), 256) +
         cnt_cost_exact(h + H_D(gn), NUM_DIST_CODES);
}

static void canon_codes(const uint8_t *len, int n, uint16_t *code) {
  int cnt[16] = {0};
  for (int i = 0; i < n; i++) cnt[len[i]]++;
  cnt[0] = 0;
  uint32_t next[16], c = 0;
  for (int l = 1; l < 16; l++) {
    c = (c + (uint32_t)cnt[l - 1]) << 1;
    next[l] = c;
  }
  for (int i = 0; i < n; i++)
    code[i] = len[i] ? (uint16_t)rev_bits(next[len[i]]++, len[i]) : 0;
}

typedef struct {
  uint8_t len[GMAX];
  uint16_t code[GMAX];
  int n, nz, s0, s1;
} hcode;

static int write_hcode(bw_t *w, const hcode *h);

/* Flattens runs of similar counts so code lengths form longer RLE runs. */
static void smooth_counts(const uint32_t *in, int n, uint32_t *out) {
  memcpy(out, in, sizeof(uint32_t) * (size_t)n);
  int i = 0;
  while (i < n) {
    if (!in[i]) {
      i++;
      continue;
    }
    int j = i + 1;
    uint64_t sum = in[i];
    uint32_t lo = in[i], hi = in[i];
    while (j < n && in[j]) {
      uint32_t v = in[j];
      uint32_t nlo = v < lo ? v : lo, nhi = v > hi ? v : hi;
      if (nhi - nlo > 3 && (uint64_t)nhi * 4 > (uint64_t)nlo * 5) break;
      lo = nlo;
      hi = nhi;
      sum += v;
      j++;
    }
    if (j - i >= 4) {
      uint32_t avg = (uint32_t)((sum + (uint64_t)(j - i) / 2) / (uint64_t)(j - i));
      for (int k = i; k < j; k++) out[k] = avg ? avg : 1;
    }
    i = j;
  }
}

static int hcode_build(hcode *h, const uint32_t *cnt, int n) {
  h->n = n;
  h->nz = 0;
  h->s0 = h->s1 = -1;
  for (int i = 0; i < n; i++)
    if (cnt[i]) {
      if (h->nz == 0)
        h->s0 = i;
      else if (h->nz == 1)
        h->s1 = i;
      h->nz++;
    }
  int err = huff_lengths(cnt, n, 15, h->len);
  if (err) return err;
  if (h->nz > 8) {
    uint32_t sm[GMAX];
    uint8_t l2[GMAX];
    smooth_counts(cnt, n, sm);
    if (!huff_lengths(sm, n, 15, l2) && memcmp(l2, h->len, (size_t)n)) {
      uint64_t d1 = 0, d2 = 0;
      for (int i = 0; i < n; i++) {
        d1 += (uint64_t)cnt[i] * h->len[i];
        d2 += (uint64_t)cnt[i] * l2[i];
      }
      bw_t c1 = {0}, c2 = {0};
      write_hcode(&c1, h);
      uint8_t save[GMAX];
      memcpy(save, h->len, (size_t)n);
      memcpy(h->len, l2, (size_t)n);
      write_hcode(&c2, h);
      if (d2 + c2.bits >= d1 + c1.bits) memcpy(h->len, save, (size_t)n);
    }
  }
  canon_codes(h->len, n, h->code);
  if (h->nz == 1) h->len[h->s0] = 0;
  return PD_OK;
}

PD_INLINE void put_sym(bw_t *w, const hcode *h, int s) {
  bw_put(w, h->code[s], h->len[s]);
}

typedef struct {
  uint8_t code, extra;
} cltok;

static int rle_lengths(const uint8_t *len, int n, cltok *out) {
  int k = 0, prev = 8, i = 0;
  while (i < n) {
    int v = len[i], run = 1;
    while (i + run < n && len[i + run] == v) run++;
    i += run;
    if (v == 0) {
      while (run >= 11) {
        int r = run > 138 ? 138 : run;
        if (run - r > 0 && run - r < 3 && r - 3 >= 11) r -= 3;
        out[k].code = 18;
        out[k++].extra = (uint8_t)(r - 11);
        run -= r;
      }
      if (run >= 3) {
        out[k].code = 17;
        out[k++].extra = (uint8_t)(run - 3);
        run = 0;
      }
      while (run-- > 0) {
        out[k].code = 0;
        out[k++].extra = 0;
      }
    } else {
      if (v != prev) {
        out[k].code = (uint8_t)v;
        out[k++].extra = 0;
        prev = v;
        run--;
      }
      while (run >= 3) {
        int r = run > 6 ? 6 : run;
        if (run - r > 0 && run - r < 3 && r > 3) r = run - 3 < 6 ? run - 3 : 3;
        out[k].code = 16;
        out[k++].extra = (uint8_t)(r - 3);
        run -= r;
      }
      while (run-- > 0) {
        out[k].code = (uint8_t)v;
        out[k++].extra = 0;
      }
    }
  }
  return k;
}

static const uint8_t kClExtra[19] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                     0, 0, 0, 0, 0, 0, 2, 3, 7};

static int write_hcode(bw_t *w, const hcode *h) {
  if (h->nz == 0) {
    bw_put(w, 1, 1);
    bw_put(w, 0, 1);
    bw_put(w, 0, 1);
    bw_put(w, 0, 1);
    return PD_OK;
  }
  if (h->nz <= 2 && h->s0 < 256 && (h->nz == 1 || h->s1 < 256)) {
    bw_put(w, 1, 1);
    bw_put(w, (uint32_t)h->nz - 1, 1);
    if (h->s0 < 2) {
      bw_put(w, 0, 1);
      bw_put(w, (uint32_t)h->s0, 1);
    } else {
      bw_put(w, 1, 1);
      bw_put(w, (uint32_t)h->s0, 8);
    }
    if (h->nz == 2) bw_put(w, (uint32_t)h->s1, 8);
    return PD_OK;
  }
  uint8_t lens[GMAX];
  memcpy(lens, h->len, (size_t)h->n);
  if (h->nz == 1) lens[h->s0] = 1;
  int last = h->n - 1;
  while (last > 0 && !lens[last]) last--;
  cltok toks[GMAX], ttoks[GMAX];
  int nt = rle_lengths(lens, h->n, toks);
  int ntt = rle_lengths(lens, last + 1, ttoks);
  uint32_t clc[19] = {0};
  for (int i = 0; i < nt; i++) clc[toks[i].code]++;
  uint8_t cll[19];
  uint16_t clcode[19];
  int err = huff_lengths(clc, 19, 7, cll);
  if (err) return err;
  int clnz = 0;
  for (int i = 0; i < 19; i++) clnz += clc[i] != 0;
  canon_codes(cll, 19, clcode);
  uint8_t eff[19];
  for (int i = 0; i < 19; i++) eff[i] = clnz == 1 ? 0 : cll[i];
  size_t full = 0, trim = 0;
  for (int i = 0; i < nt; i++) full += eff[toks[i].code] + kClExtra[toks[i].code];
  int use_trim = 0, tk = 0;
  for (int i = 0; i < ntt; i++) {
    if (!clc[ttoks[i].code]) {
      trim = SIZE_MAX;
      break;
    }
    trim += eff[ttoks[i].code] + kClExtra[ttoks[i].code];
  }
  if (trim != SIZE_MAX && ntt >= 2) {
    while (tk < 7 && (uint32_t)(ntt - 2) >= (1u << (2 + 2 * tk))) tk++;
    trim += (size_t)(3 + 2 + 2 * tk);
    if (trim < full) use_trim = 1;
  }
  bw_put(w, 0, 1);
  int ncl = 19;
  while (ncl > 4 && cll[kCLOrder[ncl - 1]] == 0) ncl--;
  bw_put(w, (uint32_t)ncl - 4, 4);
  for (int i = 0; i < ncl; i++) bw_put(w, cll[kCLOrder[i]], 3);
  const cltok *tt = use_trim ? ttoks : toks;
  int ntok = use_trim ? ntt : nt;
  if (use_trim) {
    bw_put(w, 1, 1);
    bw_put(w, (uint32_t)tk, 3);
    bw_put(w, (uint32_t)ntt - 2, 2 + 2 * tk);
  } else {
    bw_put(w, 0, 1);
  }
  for (int i = 0; i < ntok; i++) {
    int c = tt[i].code;
    bw_put(w, clcode[c], eff[c]);
    if (kClExtra[c]) bw_put(w, tt[i].extra, kClExtra[c]);
  }
  return PD_OK;
}

/* ---- VP8L encoder: LZ77 matching and parsing ---- */

#define MFK 3

typedef struct {
  const uint32_t *px;
  uint32_t w, h;
  size_t n;
  uint16_t *mlen, *rl, *ra;
  uint32_t *mcode;
  uint32_t code1, codew;
} mf_t;

static void mf_free(mf_t *m) {
  free(m->mlen);
  free(m->rl);
  free(m->ra);
  free(m->mcode);
}

/* Matches this long are good enough to stop the chain walk. */
#define GOOD_LEN 256
static int mf_build(mf_t *m, const uint32_t *px, uint32_t w, uint32_t h,
                    int iters, uint32_t window) {
  memset(m, 0, sizeof(*m));
  m->px = px;
  m->w = w;
  m->h = h;
  m->n = (size_t)w * h;
  size_t n = m->n;
  m->mlen = (uint16_t *)calloc((n + 1) * MFK, 2);
  m->rl = (uint16_t *)calloc(n + 1, 2);
  m->ra = (uint16_t *)calloc(n + 1, 2);
  m->mcode = (uint32_t *)calloc((n + 1) * MFK, 4);
  if (!m->mlen || !m->rl || !m->ra || !m->mcode) return PD_ERR_NOMEM;
  m->code1 = dist_to_code(1, w);
  m->codew = dist_to_code(w, w);
  for (size_t i = n; i-- > 1;) {
    if (px[i] == px[i - 1]) {
      uint32_t r = (uint32_t)m->rl[i + 1] + 1;
      m->rl[i] = (uint16_t)(r > MAX_LEN ? MAX_LEN : r);
    }
    if (i >= w && px[i] == px[i - w]) {
      uint32_t r = (uint32_t)m->ra[i + 1] + 1;
      m->ra[i] = (uint16_t)(r > MAX_LEN ? MAX_LEN : r);
    }
  }
  if (iters <= 0 || n < 3) return PD_OK;
  if (window > MAX_DIST) window = MAX_DIST;
  int hbits = 10;
  while (hbits < 20 && ((size_t)1 << hbits) < n) hbits++;
  int32_t *head = (int32_t *)malloc(sizeof(int32_t) << hbits);
  int32_t *prev = (int32_t *)malloc(sizeof(int32_t) * n);
  if (!head || !prev) {
    free(head);
    free(prev);
    return PD_ERR_NOMEM;
  }
  memset(head, 0xff, sizeof(int32_t) << hbits);
  for (size_t i = 0; i + 1 < n; i++) {
    uint32_t hv = (px[i] * 0x9e3779b1u) ^ (px[i + 1] * 0x85ebca6bu);
    hv = (hv ^ (hv >> 15)) >> (32 - hbits);
    prev[i] = head[hv];
    head[hv] = (int32_t)i;
  }
  free(head);
  int it_cur = iters, good_cnt = 0, blk = 0;
  /* Backward scan: a match found at p usually extends to p-1, p-2, ...
   * so most positions inherit a match without searching the chain. */
  size_t p = n - 1;
  while (p-- > 0) {
    if (++blk == 1024) {
      it_cur = good_cnt < 64 ? (iters / 4 > 4 ? iters / 4 : 4) : iters;
      blk = good_cnt = 0;
    }
    const size_t maxl = n - p < MAX_LEN ? n - p : MAX_LEN;
    const uint32_t *b = px + p;
    uint32_t bl = m->rl[p] > m->ra[p] ? m->rl[p] : m->ra[p];
    uint32_t bd = 0, sl[MFK], sd[MFK];
    int ns = 0;
    int32_t j = bl >= (uint32_t)GOOD_LEN || bl >= maxl ? -1 : prev[p];
    int it = it_cur;
    while (j >= 0 && it-- > 0) {
      size_t d = p - (size_t)j;
      if (d > window) break;
      const uint32_t *a = px + j;
      if (a[bl] == b[bl] && a[0] == b[0]) {
        size_t l = 0;
        while (l < maxl && a[l] == b[l]) l++;
        if (l > bl) {
          bl = (uint32_t)l;
          bd = (uint32_t)d;
          if (l > 1) {
            for (int k = (ns < MFK ? ns : MFK - 1); k > 0; k--) {
              sl[k] = sl[k - 1];
              sd[k] = sd[k - 1];
            }
            sl[0] = bl;
            sd[0] = bd;
            if (ns < MFK) ns++;
          }
          if (l == maxl || l >= (size_t)GOOD_LEN) break;
        }
      }
      j = prev[j];
    }
    good_cnt += bl >= 4;
    uint32_t sc[MFK];
    for (int k = 0; k < ns; k++) sc[k] = dist_to_code(sd[k], w);
    for (;;) {
      for (int k = 0; k < ns; k++) {
        m->mlen[p * MFK + k] = (uint16_t)sl[k];
        m->mcode[p * MFK + k] = sc[k];
      }
      if (!ns || p == 0) break;
      if (p < sd[0] + 1 || px[p - 1] != px[p - 1 - sd[0]]) break;
      if (sl[0] >= MAX_LEN && sd[0] != 1) break;
      p--;
      int k2 = 0;
      for (int k = 0; k < ns; k++) {
        if (p < sd[k] || px[p] != px[p - sd[k]]) continue;
        sl[k2] = sl[k] < MAX_LEN ? sl[k] + 1 : MAX_LEN;
        sc[k2] = sc[k];
        sd[k2++] = sd[k];
      }
      ns = k2;
    }
  }
  free(prev);
  return PD_OK;
}

static size_t parse_greedy(const mf_t *m, tok *out) {
  size_t i = 0, k = 0, n = m->n;
  while (i < n) {
    uint32_t l = m->mlen[i * MFK], c = m->mcode[i * MFK];
    if (m->rl[i] >= l) {
      l = m->rl[i];
      c = m->code1;
    }
    if (m->ra[i] > l) {
      l = m->ra[i];
      c = m->codew;
    }
    if (l >= 3) {
      out[k].kind = T_COPY;
      out[k].len = (uint16_t)l;
      out[k].v = c;
      i += l;
    } else {
      out[k].kind = T_LIT;
      out[k].len = 1;
      out[k].v = m->px[i];
      i++;
    }
    k++;
  }
  return k;
}

PD_INLINE uint32_t cache_key(uint32_t c, int bits) {
  return (c * 0x1e35a7bdu) >> (32 - bits);
}

static void cache_hits(const uint32_t *px, size_t n, int cb, int16_t *hit) {
  uint32_t cache[1 << MAX_CACHE_BITS];
  memset(cache, 0, sizeof(uint32_t) << cb);
  for (size_t i = 0; i < n; i++) {
    uint32_t k = cache_key(px[i], cb);
    hit[i] = cache[k] == px[i] ? (int16_t)k : -1;
    cache[k] = px[i];
  }
}

static void apply_cache(tok *t, size_t nt, const int16_t *hit) {
  size_t pos = 0;
  for (size_t i = 0; i < nt; i++) {
    if (t[i].kind != T_COPY) {
      if (hit && hit[pos] >= 0) {
        t[i].kind = T_CACHE;
        t[i].v = (uint32_t)hit[pos];
      }
      pos++;
    } else {
      pos += t[i].len;
    }
  }
}

static void tokens_histo(const tok *t, size_t nt, int gn, uint32_t *h) {
  memset(h, 0, sizeof(uint32_t) * HSIZE(gn));
  for (size_t i = 0; i < nt; i++) histo_add(h, gn, &t[i]);
}

static float tokens_extra(const tok *t, size_t nt) {
  size_t e = 0;
  for (size_t i = 0; i < nt; i++)
    if (t[i].kind == T_COPY) {
      int eb;
      uint32_t ex;
      dist_sym(t[i].v, &eb, &ex);
      e += (size_t)g_lext[t[i].len] + (size_t)eb;
    }
  return (float)e;
}

/* Picks color cache bits (0..10) minimizing estimated size. */
static int choose_cache_bits(const uint32_t *px, const tok *t, size_t nt,
                             int maxb) {
  if (maxb > 10) maxb = 10;
  uint32_t *hs[11];
  uint32_t *caches = (uint32_t *)calloc((size_t)2 << maxb, sizeof(uint32_t));
  int gnmax = GREEN_BASE + (1 << maxb);
  uint32_t *pool = (uint32_t *)calloc((size_t)(maxb + 1) * HSIZE(gnmax), 4);
  if (!caches || !pool) {
    free(caches);
    free(pool);
    return 0;
  }
  for (int b = 0; b <= maxb; b++) hs[b] = pool + (size_t)b * HSIZE(gnmax);
  size_t pos = 0;
  for (size_t i = 0; i < nt; i++) {
    if (t[i].kind == T_COPY) {
      int eb;
      uint32_t ex;
      int ds = dist_sym(t[i].v, &eb, &ex);
      for (int b = 0; b <= maxb; b++) {
        int gn = GREEN_BASE + (b ? 1 << b : 0);
        hs[b][256 + g_lsym[t[i].len]]++;
        hs[b][H_D(gn) + ds]++;
      }
      for (uint32_t k = 0; k < t[i].len; k++) {
        uint32_t c = px[pos + k], hv = c * 0x1e35a7bdu;
        for (int b = 1; b <= maxb; b++) caches[(1u << b) + (hv >> (32 - b))] = c;
      }
      pos += t[i].len;
    } else {
      uint32_t c = px[pos], hv = c * 0x1e35a7bdu;
      for (int b = 0; b <= maxb; b++) {
        int gn = GREEN_BASE + (b ? 1 << b : 0);
        uint32_t k = b ? hv >> (32 - b) : 0;
        if (b && caches[(1u << b) + k] == c) {
          hs[b][GREEN_BASE + k]++;
        } else {
          hs[b][(c >> 8) & 255]++;
          hs[b][H_R(gn) + ((c >> 16) & 255)]++;
          hs[b][H_B(gn) + (c & 255)]++;
          hs[b][H_A(gn) + (c >> 24)]++;
        }
        if (b) caches[(1u << b) + k] = c;
      }
      pos++;
    }
  }
  int best = 0;
  float bc = 0;
  for (int b = 0; b <= maxb; b++) {
    float c = histo_cost_exact(hs[b], GREEN_BASE + (b ? 1 << b : 0));
    if (b == 0 || c < bc) {
      bc = c;
      best = b;
    }
  }
  free(caches);
  free(pool);
  return best;
}

typedef struct {
  float *g, *r, *b, *a, *d;
  float lcost[MAX_LEN + 1];
  float dext[NUM_DIST_CODES];
  float buf[GMAX + 808];
} cmodel;

static void seg_costs(const uint32_t *c, int n, float *out) {
  uint32_t tot = 0;
  int nz = 0;
  for (int i = 0; i < n; i++) {
    tot += c[i];
    nz += c[i] != 0;
  }
  float lt = flog2(tot);
  for (int i = 0; i < n; i++) {
    if (nz <= 1)
      out[i] = c[i] ? 0.f : lt + 2.f;
    else
      out[i] = c[i] ? lt - flog2(c[i]) : lt + 2.f;
  }
}

/* Costs from real Huffman code lengths: Huffman spends at least one bit per
 * symbol, which -pd_log2(p) badly underestimates for skewed residuals. */
static void seg_costs_huff(const uint32_t *c, int n, float *out) {
  uint8_t len[GMAX];
  uint32_t tot = 0;
  int nz = 0;
  for (int i = 0; i < n; i++) {
    tot += c[i];
    nz += c[i] != 0;
  }
  if (nz <= 1 || huff_lengths(c, n, 15, len)) {
    seg_costs(c, n, out);
    return;
  }
  float lt = flog2(tot) + 2.f;
  if (lt > 17.f) lt = 17.f;
  for (int i = 0; i < n; i++) out[i] = c[i] ? (float)len[i] : lt;
}

static void model_build(cmodel *cm, const uint32_t *h, int gn) {
  cm->g = cm->buf;
  cm->r = cm->buf + H_R(gn);
  cm->b = cm->buf + H_B(gn);
  cm->a = cm->buf + H_A(gn);
  cm->d = cm->buf + H_D(gn);
  seg_costs_huff(h, gn, cm->g);
  seg_costs_huff(h + H_R(gn), 256, cm->r);
  seg_costs_huff(h + H_B(gn), 256, cm->b);
  seg_costs_huff(h + H_A(gn), 256, cm->a);
  seg_costs_huff(h + H_D(gn), NUM_DIST_CODES, cm->d);
  for (int l = 1; l <= MAX_LEN; l++)
    cm->lcost[l] = cm->g[256 + g_lsym[l]] + (float)g_lext[l];
  for (int s = 0; s < NUM_DIST_CODES; s++)
    cm->dext[s] = cm->d[s] + (float)(s < 4 ? 0 : (s - 2) >> 1);
}

PD_INLINE float model_dcost(const cmodel *cm, uint32_t code) {
  int eb;
  uint32_t ex;
  return cm->dext[dist_sym(code, &eb, &ex)];
}

PD_INLINE float model_lit(const cmodel *cm, uint32_t c) {
  return cm->g[(c >> 8) & 255] + cm->r[(c >> 16) & 255] + cm->b[c & 255] +
         cm->a[c >> 24];
}

typedef struct {
  uint64_t *st;
} dpbuf;

PD_INLINE uint64_t dp_pack(float c, uint32_t from) {
  uint32_t u;
  memcpy(&u, &c, 4);
  return (uint64_t)u << 32 | from;
}

/* Shortest-path parse under the cost model.  Each state packs the path
 * cost (a non-negative float, so its bits order like integers) with the
 * incoming edge (candidate << 13 | length), so relaxing is a plain min. */
static size_t parse_dp(const mf_t *m, const cmodel *cm, const int16_t *hit,
                       int cap, dpbuf *db, tok *out) {
  const size_t n = m->n;
  uint64_t *st = db->st;
  const float c1 = model_dcost(cm, m->code1), cw = model_dcost(cm, m->codew);
  st[0] = 0;
  for (size_t i = 1; i <= n; i++) st[i] = (uint64_t)0x7f7fffffu << 32;
  for (size_t i = 0; i < n; i++) {
    uint32_t cu = (uint32_t)(st[i] >> 32);
    float c0;
    memcpy(&c0, &cu, 4);
    uint32_t px = m->px[i];
    float lc = model_lit(cm, px);
    if (hit && hit[i] >= 0) {
      float cc = cm->g[GREEN_BASE + hit[i]];
      if (cc < lc) lc = cc;
    }
    uint64_t v = dp_pack(c0 + lc, 0);
    if (v < st[i + 1]) st[i + 1] = v;
    uint32_t done_code[MFK + 2], done_len[MFK + 2];
    int ndone = 0;
    for (int k = 0; k < MFK + 2; k++) {
      uint32_t L, code, lo = 1;
      float dc;
      int cont;
      if (k < MFK) {
        L = m->mlen[i * MFK + k];
        if (!L) continue;
        code = m->mcode[i * MFK + k];
        dc = model_dcost(cm, code);
        if (k + 1 < MFK && m->mlen[i * MFK + k + 1])
          lo = (uint32_t)m->mlen[i * MFK + k + 1] + 1;
        cont = k == 0 && i > 0 && m->mlen[(i - 1) * MFK] == L + 1 &&
               m->mcode[(i - 1) * MFK] == code;
      } else if (k == MFK) {
        L = m->rl[i];
        code = m->code1;
        dc = c1;
        cont = i > 0 && m->rl[i - 1] > 0;
      } else {
        L = m->ra[i];
        code = m->codew;
        dc = cw;
        cont = i > 0 && m->ra[i - 1] > 0;
      }
      if (!L) continue;
      {
        int dup = 0;
        for (int q = 0; q < ndone; q++)
          if (done_code[q] == code && done_len[q] >= L) dup = 1;
        if (dup) continue;
        done_code[ndone] = code;
        done_len[ndone++] = L;
      }
      const float base = c0 + dc;
      const uint32_t tag = (uint32_t)k << 13;
      uint32_t lim = L;
      if (L > (uint32_t)cap) lim = cont ? 0 : (uint32_t)cap;
      uint64_t *sp = st + i;
      for (uint32_t l = lo; l <= lim; l++) {
        uint64_t q = dp_pack(base + cm->lcost[l], tag | l);
        sp[l] = q < sp[l] ? q : sp[l];
      }
      if (lim < L) {
        uint64_t q = dp_pack(base + cm->lcost[L], tag | L);
        if (q < sp[L]) sp[L] = q;
      }
    }
  }
  size_t k = 0, j = n;
  while (j > 0) {
    uint32_t from = (uint32_t)(st[j] & 0xffff);
    uint32_t l = from & 0x1fff, kk = from >> 13;
    if (l == 0) {
      out[k].kind = T_LIT;
      out[k].len = 1;
      out[k].v = m->px[j - 1];
      j--;
    } else {
      size_t i = j - l;
      out[k].kind = T_COPY;
      out[k].len = (uint16_t)l;
      out[k].v = kk < MFK ? m->mcode[i * MFK + kk]
                 : kk == MFK ? m->code1 : m->codew;
      j = i;
    }
    k++;
  }
  for (size_t a = 0, b = k - 1; a < b; a++, b--) {
    tok t = out[a];
    out[a] = out[b];
    out[b] = t;
  }
  size_t pos = 0;
  for (size_t i = 0; i < k; i++) {
    if (out[i].kind == T_LIT) {
      if (hit && hit[pos] >= 0 &&
          cm->g[GREEN_BASE + hit[pos]] <= model_lit(cm, out[i].v)) {
        out[i].kind = T_CACHE;
        out[i].v = (uint32_t)hit[pos];
      }
      pos++;
    } else {
      pos += out[i].len;
    }
  }
  return k;
}

/* ---- VP8L encoder: histogram clustering (entropy image) ---- */

static float merged_cost(const uint32_t *a, const uint32_t *b, int gn,
                         uint32_t *tmp) {
  int hs = HSIZE(gn);
  for (int i = 0; i < hs; i++) tmp[i] = a[i] + b[i];
  return histo_cost(tmp, gn);
}

typedef struct {
  uint32_t idx, cnt;
} spent;

PD_INLINE int tok_syms(const tok *t, int gn, uint32_t *o) {
  if (t->kind == T_LIT) {
    uint32_t v = t->v;
    o[0] = (v >> 8) & 255;
    o[1] = (uint32_t)H_R(gn) + ((v >> 16) & 255);
    o[2] = (uint32_t)H_B(gn) + (v & 255);
    o[3] = (uint32_t)H_A(gn) + (v >> 24);
    return 4;
  }
  if (t->kind == T_CACHE) {
    o[0] = GREEN_BASE + t->v;
    return 1;
  }
  int eb;
  uint32_t ex;
  o[0] = 256u + g_lsym[t->len];
  o[1] = (uint32_t)H_D(gn) + (uint32_t)dist_sym(t->v, &eb, &ex);
  return 2;
}

/* Clusters per-tile histograms; writes cluster index per tile into map. */
static int cluster_tiles(const tok *t, size_t nt, uint32_t w, uint32_t h,
                         int hb, int gn, int maxc, int refine,
                         uint16_t *map, int *ncl_out) {
  const uint32_t tw = subsz(w, hb), th = subsz(h, hb);
  const size_t T = (size_t)tw * th, HS = HSIZE(gn);
  int err = PD_ERR_NOMEM, ncl = 0;
  int32_t *assign = (int32_t *)malloc(sizeof(int32_t) * T);
  uint32_t *tmp = (uint32_t *)calloc(HS, 4);
  size_t *noff = (size_t *)calloc(T + 1, sizeof(size_t));
  uint32_t *tid = (uint32_t *)malloc(4 * (nt ? nt : 1));
  uint32_t *syms = NULL, *touched = NULL, *cl = NULL;
  float *ccost = NULL, *sav = NULL, *bits = NULL;
  spent *nzl = NULL;
  if (!assign || !tmp || !noff || !tid) goto done;
  {
    uint32_t x = 0, y = 0;
    size_t tot = 0;
    for (size_t i = 0; i < nt; i++) {
      uint32_t ti = (y >> hb) * tw + (x >> hb), o[4];
      tid[i] = ti;
      int k = tok_syms(&t[i], gn, o);
      noff[ti + 1] += (size_t)k;
      tot += (size_t)k;
      x += t[i].len;
      while (x >= w) {
        x -= w;
        y++;
      }
    }
    for (size_t i = 0; i < T; i++) noff[i + 1] += noff[i];
    syms = (uint32_t *)malloc(4 * (tot ? tot : 1));
    size_t *fill = (size_t *)malloc(sizeof(size_t) * T);
    if (!syms || !fill) {
      free(fill);
      goto done;
    }
    memcpy(fill, noff, sizeof(size_t) * T);
    for (size_t i = 0; i < nt; i++) {
      uint32_t o[4];
      int k = tok_syms(&t[i], gn, o);
      for (int q = 0; q < k; q++) syms[fill[tid[i]]++] = o[q];
    }
    free(fill);
    nzl = (spent *)malloc(sizeof(spent) * (tot ? tot : 1));
    touched = (uint32_t *)malloc(4 * HS);
    if (!nzl || !touched) goto done;
    size_t o = 0;
    for (size_t i = 0; i < T; i++) {
      size_t a0 = noff[i], a1 = noff[i + 1];
      int nt2 = 0;
      for (size_t q = a0; q < a1; q++)
        if (!tmp[syms[q]]++) touched[nt2++] = syms[q];
      noff[i] = o;
      for (int q = 0; q < nt2; q++) {
        nzl[o].idx = touched[q];
        nzl[o++].cnt = tmp[touched[q]];
        tmp[touched[q]] = 0;
      }
    }
    noff[T] = o;
  }
  int nne = 0;
  for (size_t i = 0; i < T; i++) {
    assign[i] = noff[i + 1] > noff[i] ? 0 : -1;
    nne += assign[i] == 0;
  }
  const int BIN_LIMIT = 64;
  int nbins;
  if (nne <= BIN_LIMIT) {
    nbins = 0;
    for (size_t i = 0; i < T; i++)
      if (assign[i] >= 0) assign[i] = nbins++;
  } else {
    float *f = (float *)malloc(sizeof(float) * 3 * T);
    if (!f) goto done;
    float mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f};
    for (size_t i = 0; i < T; i++) {
      if (assign[i] < 0) continue;
      uint32_t tot[3] = {0, 0, 0};
      float sm[3] = {0, 0, 0};
      for (size_t q = noff[i]; q < noff[i + 1]; q++) {
        uint32_t idx = nzl[q].idx;
        int c = idx < (uint32_t)gn ? 0 : idx < (uint32_t)H_B(gn) ? 1
                : idx < (uint32_t)H_A(gn) ? 2 : -1;
        if (c < 0) continue;
        tot[c] += nzl[q].cnt;
        sm[c] += fxlog(nzl[q].cnt);
      }
      for (int c = 0; c < 3; c++) {
        float e = tot[c] ? (fxlog(tot[c]) - sm[c]) / (float)tot[c] : 0.f;
        f[i * 3 + c] = e;
        if (e < mn[c]) mn[c] = e;
        if (e > mx[c]) mx[c] = e;
      }
    }
    const int Q = 4;
    int binid[64];
    for (int i = 0; i < 64; i++) binid[i] = -1;
    nbins = 0;
    for (size_t i = 0; i < T; i++) {
      if (assign[i] < 0) continue;
      int key = 0;
      for (int c = 0; c < 3; c++) {
        float r = mx[c] - mn[c];
        int q = r > 1e-6f ? (int)((f[i * 3 + c] - mn[c]) / r * Q) : 0;
        q = q < 0 ? 0 : q >= Q ? Q - 1 : q;
        key = key * Q + q;
      }
      if (binid[key] < 0) binid[key] = nbins++;
      assign[i] = binid[key];
    }
    free(f);
  }
  ncl = nbins;
  {
    size_t nc1 = (size_t)(ncl ? ncl : 1);
    cl = (uint32_t *)calloc(nc1 * HS, 4);
    ccost = (float *)malloc(sizeof(float) * nc1);
    sav = (float *)malloc(sizeof(float) * nc1 * nc1);
    if (!cl || !ccost || !sav) goto done;
  }
  for (size_t i = 0; i < T; i++)
    if (assign[i] >= 0)
      for (size_t q = noff[i]; q < noff[i + 1]; q++)
        cl[(size_t)assign[i] * HS + nzl[q].idx] += nzl[q].cnt;
  {
    int *alive = (int *)malloc(sizeof(int) * (size_t)(ncl ? ncl : 1));
    int *remap = (int *)malloc(sizeof(int) * (size_t)(ncl ? ncl : 1));
    if (!alive || !remap) {
      free(alive);
      free(remap);
      goto done;
    }
    for (int i = 0; i < ncl; i++) {
      alive[i] = 1;
      remap[i] = i;
      ccost[i] = histo_cost(cl + (size_t)i * HS, gn);
    }
    for (int i = 0; i < ncl; i++)
      for (int j = i + 1; j < ncl; j++)
        sav[i * ncl + j] = ccost[i] + ccost[j] -
                           merged_cost(cl + (size_t)i * HS,
                                       cl + (size_t)j * HS, gn, tmp);
    int live = ncl;
    while (live > 1) {
      int bi = -1, bj = -1;
      float bs = -3e38f;
      for (int i = 0; i < ncl; i++) {
        if (!alive[i]) continue;
        for (int j = i + 1; j < ncl; j++)
          if (alive[j] && sav[i * ncl + j] > bs) {
            bs = sav[i * ncl + j];
            bi = i;
            bj = j;
          }
      }
      if (bi < 0 || (bs <= 0 && live <= maxc)) break;
      uint32_t *a = cl + (size_t)bi * HS, *b = cl + (size_t)bj * HS;
      for (size_t k = 0; k < HS; k++) {
        a[k] += b[k];
        b[k] = 0;
      }
      alive[bj] = 0;
      remap[bj] = bi;
      live--;
      ccost[bi] = histo_cost(a, gn);
      for (int j = 0; j < ncl; j++) {
        if (!alive[j] || j == bi) continue;
        int lo = j < bi ? j : bi, hi = j < bi ? bi : j;
        sav[lo * ncl + hi] = ccost[lo] + ccost[hi] -
                             merged_cost(cl + (size_t)lo * HS,
                                         cl + (size_t)hi * HS, gn, tmp);
      }
    }
    for (size_t i = 0; i < T; i++)
      if (assign[i] >= 0) {
        int c = assign[i];
        while (remap[c] != c) c = remap[c];
        assign[i] = c;
      }
    int k = 0;
    for (int i = 0; i < ncl; i++) remap[i] = alive[i] ? k++ : -1;
    for (int i = 0; i < ncl; i++)
      if (alive[i] && remap[i] != i)
        memcpy(cl + (size_t)remap[i] * HS, cl + (size_t)i * HS, 4 * HS);
    for (size_t i = 0; i < T; i++)
      if (assign[i] >= 0) assign[i] = remap[assign[i]];
    ncl = k;
    free(alive);
    free(remap);
  }
  if (refine > 0 && ncl > 1) {
    bits = (float *)malloc(sizeof(float) * (size_t)ncl * HS);
    if (!bits) goto done;
    for (int it = 0; it < refine; it++) {
      for (int c = 0; c < ncl; c++) {
        const uint32_t *hh = cl + (size_t)c * HS;
        float *bb = bits + (size_t)c * HS;
        seg_costs(hh, gn, bb);
        seg_costs(hh + H_R(gn), 256, bb + H_R(gn));
        seg_costs(hh + H_B(gn), 256, bb + H_B(gn));
        seg_costs(hh + H_A(gn), 256, bb + H_A(gn));
        seg_costs(hh + H_D(gn), NUM_DIST_CODES, bb + H_D(gn));
      }
      int changed = 0;
      for (size_t i = 0; i < T; i++) {
        if (assign[i] < 0) continue;
        int best = assign[i];
        float bc = 3e38f;
        for (int c = 0; c < ncl; c++) {
          const float *bb = bits + (size_t)c * HS;
          float sm = 0;
          for (size_t q = noff[i]; q < noff[i + 1]; q++)
            sm += bb[nzl[q].idx] * (float)nzl[q].cnt;
          if (sm < bc) {
            bc = sm;
            best = c;
          }
        }
        if (best != assign[i]) changed++;
        assign[i] = best;
      }
      memset(cl, 0, 4 * HS * (size_t)ncl);
      for (size_t i = 0; i < T; i++)
        if (assign[i] >= 0)
          for (size_t q = noff[i]; q < noff[i + 1]; q++)
            cl[(size_t)assign[i] * HS + nzl[q].idx] += nzl[q].cnt;
      if (!changed) break;
    }
    int *remap = (int *)malloc(sizeof(int) * (size_t)ncl);
    if (!remap) goto done;
    int k = 0;
    for (int c = 0; c < ncl; c++) {
      uint32_t sm = 0;
      for (size_t q = 0; q < HS; q++) sm |= cl[(size_t)c * HS + q];
      remap[c] = sm ? k++ : -1;
    }
    for (size_t i = 0; i < T; i++)
      if (assign[i] >= 0) assign[i] = remap[assign[i]];
    ncl = k;
    free(remap);
  }
  {
    int last = 0;
    for (size_t i = 0; i < T; i++) {
      if (assign[i] < 0) {
        size_t up = i >= tw ? i - tw : i;
        assign[i] = (i % tw) ? last : (up != i ? assign[up] : 0);
      }
      map[i] = (uint16_t)assign[i];
      last = assign[i];
    }
  }
  if (ncl < 1) ncl = 1;
  *ncl_out = ncl;
  err = PD_OK;
done:
  free(assign);
  free(tmp);
  free(noff);
  free(tid);
  free(syms);
  free(touched);
  free(cl);
  free(ccost);
  free(sav);
  free(bits);
  free(nzl);
  return err;
}

/* ---- VP8L encoder: image stream ---- */

typedef struct {
  int iters;
  uint32_t window;
  int cap, dp_iters, cache_max;
  int hb_lo, hb_hi, max_clusters, refine, cache_tries;
} sparams;

static int enc_stream(const uint32_t *px, uint32_t w, uint32_t h, int level0,
                      const sparams *sp, bw_t *bw);

static const sparams kSubParams = {32, 1u << 20, 16, 1, 6, 0, 0, 1, 0, 1};

static int write_stream(bw_t *bw, uint32_t w, uint32_t h, const tok *t,
                        size_t nt, int cb, int level0, int hb,
                        const uint16_t *map, int ncl) {
  const int gn = GREEN_BASE + (cb ? 1 << cb : 0);
  const size_t HS = HSIZE(gn);
  int err = PD_OK;
  bw_put(bw, cb ? 1 : 0, 1);
  if (cb) bw_put(bw, (uint32_t)cb, 4);
  uint32_t tw = 1;
  if (level0) {
    bw_put(bw, hb ? 1 : 0, 1);
    if (hb) {
      bw_put(bw, (uint32_t)hb - 2, 3);
      tw = subsz(w, hb);
      uint32_t th = subsz(h, hb);
      size_t T = (size_t)tw * th;
      uint32_t *mi = (uint32_t *)malloc(4 * T);
      if (!mi) return PD_ERR_NOMEM;
      for (size_t i = 0; i < T; i++) mi[i] = (uint32_t)map[i] << 8;
      err = enc_stream(mi, tw, th, 0, &kSubParams, bw);
      free(mi);
      if (err) return err;
    }
  }
  if (!hb) ncl = 1;
  uint32_t *hs = (uint32_t *)calloc((size_t)ncl * HS, 4);
  hcode *hc = (hcode *)malloc(sizeof(hcode) * 5 * (size_t)ncl);
  if (!hs || !hc) {
    free(hs);
    free(hc);
    return PD_ERR_NOMEM;
  }
  {
    uint32_t x = 0, y = 0;
    for (size_t i = 0; i < nt; i++) {
      int g = hb ? map[(y >> hb) * tw + (x >> hb)] : 0;
      histo_add(hs + (size_t)g * HS, gn, &t[i]);
      x += t[i].len;
      while (x >= w) {
        x -= w;
        y++;
      }
    }
  }
  for (int g = 0; g < ncl && !err; g++) {
    const uint32_t *hh = hs + (size_t)g * HS;
    hcode *c = hc + g * 5;
    if (!err) err = hcode_build(&c[0], hh, gn);
    if (!err) err = hcode_build(&c[1], hh + H_R(gn), 256);
    if (!err) err = hcode_build(&c[2], hh + H_B(gn), 256);
    if (!err) err = hcode_build(&c[3], hh + H_A(gn), 256);
    if (!err) err = hcode_build(&c[4], hh + H_D(gn), NUM_DIST_CODES);
    for (int k = 0; k < 5 && !err; k++) {
      err = write_hcode(bw, &c[k]);
    }
  }
  if (!err) {
    uint32_t x = 0, y = 0;
    for (size_t i = 0; i < nt; i++) {
      int g = hb ? map[(y >> hb) * tw + (x >> hb)] : 0;
      const hcode *c = hc + g * 5;
      const tok *k = &t[i];
      if (k->kind == T_LIT) {
        uint32_t v = k->v;
        put_sym(bw, &c[0], (v >> 8) & 255);
        put_sym(bw, &c[1], (v >> 16) & 255);
        put_sym(bw, &c[2], v & 255);
        put_sym(bw, &c[3], v >> 24);
      } else if (k->kind == T_CACHE) {
        put_sym(bw, &c[0], GREEN_BASE + (int)k->v);
      } else {
        int s, eb;
        uint32_t ex;
        prefix_enc(k->len, &s, &eb, &ex);
        put_sym(bw, &c[0], 256 + s);
        if (eb) bw_put(bw, ex, eb);
        prefix_enc(k->v, &s, &eb, &ex);
        put_sym(bw, &c[4], s);
        if (eb) bw_put(bw, ex, eb);
      }
      x += k->len;
      while (x >= w) {
        x -= w;
        y++;
      }
    }
  }
  free(hs);
  free(hc);
  return err;
}

typedef struct {
  tok *t;
  size_t nt, bits;
  int cb, hb, ncl;
  uint16_t *map;
} sres;

typedef struct {
  tok *tmp;
  cmodel *cm;
  uint32_t *hist;
  int16_t *hit;
  dpbuf db;
} sscratch;

static void sres_free(sres *r) {
  free(r->t);
  free(r->map);
  memset(r, 0, sizeof(*r));
}

/* Runs cache assignment, iterated optimal parsing and entropy-image search
 * for one color cache size; fills r with the cheapest variant found. */
static int stream_try(const uint32_t *px, uint32_t w, uint32_t h, int level0,
                      const sparams *sp, const mf_t *m, const tok *t0,
                      size_t nt0, int cb, sscratch *sc, sres *r) {
  const size_t n = (size_t)w * h;
  const int gn = GREEN_BASE + (cb ? 1 << cb : 0);
  int err = PD_OK;
  uint16_t *map = NULL;
  memset(r, 0, sizeof(*r));
  r->cb = cb;
  r->ncl = 1;
  r->t = (tok *)malloc(sizeof(tok) * n);
  if (!r->t) return PD_ERR_NOMEM;
  memcpy(r->t, t0, sizeof(tok) * nt0);
  r->nt = nt0;
  const int16_t *hit = NULL;
  if (cb) {
    cache_hits(px, n, cb, sc->hit);
    hit = sc->hit;
    for (size_t i = 0; i < r->nt; i++)
      if (r->t[i].kind == T_CACHE) {
        r->t[i].kind = T_LIT;
        r->t[i].v = 0;
      }
    size_t pos = 0;
    for (size_t i = 0; i < r->nt; i++) {
      if (r->t[i].kind == T_LIT) r->t[i].v = px[pos];
      pos += r->t[i].len;
    }
    apply_cache(r->t, r->nt, hit);
  } else {
    size_t pos = 0;
    for (size_t i = 0; i < r->nt; i++) {
      if (r->t[i].kind == T_CACHE) {
        r->t[i].kind = T_LIT;
        r->t[i].v = px[pos];
      }
      pos += r->t[i].len;
    }
  }
  if (sp->dp_iters > 0) {
    uint32_t *hist = sc->hist;
    tokens_histo(r->t, r->nt, gn, hist);
    float best = histo_cost_exact(hist, gn) + tokens_extra(r->t, r->nt);
    size_t pos = 0;
    for (size_t i = 0; i < r->nt; i++) {
      if (r->t[i].kind == T_COPY)
        for (uint32_t k = 0; k < r->t[i].len; k++) {
          uint32_t v = px[pos + k];
          hist[(v >> 8) & 255]++;
          hist[H_R(gn) + ((v >> 16) & 255)]++;
          hist[H_B(gn) + (v & 255)]++;
          hist[H_A(gn) + (v >> 24)]++;
        }
      pos += r->t[i].len;
    }
    for (int it = 0; it < sp->dp_iters; it++) {
      model_build(sc->cm, hist, gn);
      size_t nt2 = parse_dp(m, sc->cm, hit, sp->cap, &sc->db, sc->tmp);
      tokens_histo(sc->tmp, nt2, gn, hist);
      float c = histo_cost_exact(hist, gn) + tokens_extra(sc->tmp, nt2);
      if (c >= best) break;
      int conv = c > best * 0.998f;
      best = c;
      tok *sw = r->t;
      r->t = sc->tmp;
      sc->tmp = sw;
      r->nt = nt2;
      if (conv) break;
    }
  }
  {
    bw_t cw = {0};
    err = write_stream(&cw, w, h, r->t, r->nt, cb, level0, 0, NULL, 1);
    if (err) return err;
    r->bits = cw.bits;
  }
  if (level0 && sp->hb_lo > 0) {
    for (int hb = sp->hb_lo; hb <= sp->hb_hi; hb++) {
      size_t T = (size_t)subsz(w, hb) * subsz(h, hb);
      if (T < 2 && hb > sp->hb_lo) break;
      free(map);
      map = (uint16_t *)malloc(2 * T);
      if (!map) return PD_ERR_NOMEM;
      int ncl;
      err = cluster_tiles(r->t, r->nt, w, h, hb, gn, sp->max_clusters,
                          sp->refine, map, &ncl);
      if (err) break;
      if (ncl <= 1) continue;
      bw_t cw = {0};
      err = write_stream(&cw, w, h, r->t, r->nt, cb, 1, hb, map, ncl);
      if (err) break;
      if (cw.bits < r->bits) {
        r->bits = cw.bits;
        r->hb = hb;
        r->ncl = ncl;
        free(r->map);
        r->map = map;
        map = NULL;
      }
    }
  }
  free(map);
  return err;
}

static int enc_stream(const uint32_t *px, uint32_t w, uint32_t h, int level0,
                      const sparams *sp, bw_t *bw) {
  const size_t n = (size_t)w * h;
  mf_t m;
  sscratch sc;
  sres best, alt;
  memset(&sc, 0, sizeof(sc));
  memset(&best, 0, sizeof(best));
  memset(&alt, 0, sizeof(alt));
  int err = mf_build(&m, px, w, h, sp->iters, sp->window);
  tok *t = (tok *)calloc(n, sizeof(tok));
  sc.tmp = (tok *)malloc(sizeof(tok) * n);
  sc.cm = (cmodel *)malloc(sizeof(cmodel));
  sc.hist = (uint32_t *)malloc(4 * HSIZE(GMAX));
  sc.hit = (int16_t *)malloc(sizeof(int16_t) * n);
  sc.db.st = (uint64_t *)malloc(8 * (n + 1));
  if (err || !t || !sc.tmp || !sc.cm || !sc.hist || !sc.hit || !sc.db.st) {
    err = PD_ERR_NOMEM;
    goto done;
  }
  size_t nt = parse_greedy(&m, t);
  {
    uint32_t *h1 = sc.hist;
    tokens_histo(t, nt, GREEN_BASE, h1);
    float cg = histo_cost_exact(h1, GREEN_BASE) + tokens_extra(t, nt);
    memset(h1, 0, 4 * HSIZE(GREEN_BASE));
    for (size_t i = 0; i < n; i++) {
      uint32_t v = px[i];
      h1[(v >> 8) & 255]++;
      h1[H_R(GREEN_BASE) + ((v >> 16) & 255)]++;
      h1[H_B(GREEN_BASE) + (v & 255)]++;
      h1[H_A(GREEN_BASE) + (v >> 24)]++;
    }
    if (histo_cost_exact(h1, GREEN_BASE) < cg) {
      for (size_t i = 0; i < n; i++) {
        t[i].kind = T_LIT;
        t[i].len = 1;
        t[i].v = px[i];
      }
      nt = n;
    }
  }
  int cb = sp->cache_max > 0 ? choose_cache_bits(px, t, nt, sp->cache_max) : 0;
  err = stream_try(px, w, h, level0, sp, &m, t, nt, cb, &sc, &best);
  if (err) goto done;
  int tried[3] = {cb, -1, -1}, ntried = 1;
  if (sp->cache_tries >= 2 && cb != 0) tried[ntried++] = 0;
  if (sp->cache_tries >= 3 && sp->cache_max > 0) {
    int c2 = choose_cache_bits(px, best.t, best.nt, sp->cache_max);
    if (c2 != cb && c2 != 0) tried[ntried++] = c2;
  }
  for (int k = 1; k < ntried; k++) {
    err = stream_try(px, w, h, level0, sp, &m, t, nt, tried[k], &sc, &alt);
    if (err) goto done;
    if (alt.bits < best.bits) {
      sres sw = best;
      best = alt;
      alt = sw;
    }
    sres_free(&alt);
  }
  err = write_stream(bw, w, h, best.t, best.nt, best.cb, level0, best.hb,
                     best.map, best.ncl);
done:
  mf_free(&m);
  free(t);
  sres_free(&best);
  sres_free(&alt);
  free(sc.tmp);
  free(sc.cm);
  free(sc.hist);
  free(sc.hit);
  free(sc.db.st);
  return err;
}

/* ---- VP8L encoder: transforms ---- */

static float delta_cost(const uint32_t *acc, uint32_t atot, const uint32_t *t,
                        const uint8_t *touched, int nt, uint32_t ttot) {
  float d = fxlog(atot + ttot) - fxlog(atot);
  for (int i = 0; i < nt; i++) {
    int b = touched[i];
    d -= fxlog(acc[b] + t[b]) - fxlog(acc[b]);
  }
  return d;
}

typedef struct {
  uint32_t cnt[256];
  uint8_t list[256];
  int n;
} thist;

PD_INLINE void th_add(thist *h, uint8_t v) {
  if (!h->cnt[v]++) h->list[h->n++] = v;
}
PD_INLINE void th_addn(thist *h, uint8_t v, uint32_t n) {
  if (!h->cnt[v]) h->list[h->n++] = v;
  h->cnt[v] += n;
}
PD_INLINE void th_clear(thist *h) {
  for (int i = 0; i < h->n; i++) h->cnt[h->list[i]] = 0;
  h->n = 0;
}

PD_INLINE uint32_t pred_at(const uint32_t *px, uint32_t w, uint32_t x,
                           uint32_t y, int mode) {
  const uint32_t *p = px + (size_t)y * w + x;
  if (y == 0) return x == 0 ? 0xff000000u : p[-1];
  if (x == 0) return p[-(ptrdiff_t)w];
  return predict(mode, p[-1], p - w);
}

/* Predicts n pixels starting at cur (x > 0, y > 0); up is the row above. */
static void pred_row(int m, const uint32_t *cur, const uint32_t *up, uint32_t n,
                     uint32_t *out) {
  ptrdiff_t i, nn = (ptrdiff_t)n;
  switch (m) {
    case 1:
      for (i = 0; i < nn; i++) out[i] = cur[i - 1];
      break;
    case 2:
      for (i = 0; i < nn; i++) out[i] = up[i];
      break;
    case 3:
      for (i = 0; i < nn; i++) out[i] = up[i + 1];
      break;
    case 4:
      for (i = 0; i < nn; i++) out[i] = up[i - 1];
      break;
    case 5:
      for (i = 0; i < nn; i++) out[i] = avg2(avg2(cur[i - 1], up[i + 1]), up[i]);
      break;
    case 6:
      for (i = 0; i < nn; i++) out[i] = avg2(cur[i - 1], up[i - 1]);
      break;
    case 7:
      for (i = 0; i < nn; i++) out[i] = avg2(cur[i - 1], up[i]);
      break;
    case 8:
      for (i = 0; i < nn; i++) out[i] = avg2(up[i - 1], up[i]);
      break;
    case 9:
      for (i = 0; i < nn; i++) out[i] = avg2(up[i], up[i + 1]);
      break;
    case 10:
      for (i = 0; i < nn; i++)
        out[i] = avg2(avg2(cur[i - 1], up[i - 1]), avg2(up[i], up[i + 1]));
      break;
    case 11:
      for (i = 0; i < nn; i++) out[i] = sel_px(cur[i - 1], up[i], up[i - 1]);
      break;
    case 12:
      for (i = 0; i < nn; i++) out[i] = clamp_full(cur[i - 1], up[i], up[i - 1]);
      break;
    case 13:
      for (i = 0; i < nn; i++)
        out[i] = clamp_half(avg2(cur[i - 1], up[i]), up[i - 1]);
      break;
    default:
      for (i = 0; i < nn; i++) out[i] = 0xff000000u;
      break;
  }
}

/* Tuned weights: near-zero residual bonus, neighbour-mode bias (bits per
 * 1024 pixels), cost of an LZ77-friendly repeated residual. */
static const float g_pzero = 0.1f, g_pbias = 15.f, g_pmatch = 1.0f;
static const float g_cczero = 0.1f, g_ccbias = 3.f;

/* Residuals equal to the left or upper residual are nearly free with LZ77,
 * so they are kept out of the histogram and charged a small fixed cost. */
static uint32_t tile_resid(const uint32_t *px, uint32_t w, uint32_t x0,
                           uint32_t x1, uint32_t y0, uint32_t y1, int m,
                           uint32_t *buf, thist *hh, int sign,
                           uint32_t (*acc)[256], float pmatch) {
  const uint32_t tw = x1 - x0;
  uint32_t nm = 0;
  for (uint32_t y = y0; y < y1; y++) {
    uint32_t *row = buf + (size_t)(y - y0) * tw;
    const uint32_t *src = px + (size_t)y * w;
    if (y == 0 || x0 == 0) {
      for (uint32_t x = x0; x < x1; x++)
        row[x - x0] = sub_px(src[x], pred_at(px, w, x, y, m));
    }
    if (y > 0) {
      uint32_t xs = x0 ? x0 : 1;
      pred_row(m, src + xs, src + xs - w, x1 - xs, row + (xs - x0));
      for (uint32_t x = xs; x < x1; x++)
        row[x - x0] = sub_px(src[x], row[x - x0]);
    }
    for (uint32_t x = x0; x < x1; x++) {
      uint32_t r = row[x - x0];
      if (pmatch >= 0 && ((x > x0 && row[x - x0 - 1] == r) ||
                            (y > y0 && (row - tw)[x - x0] == r))) {
        nm++;
        continue;
      }
      if (hh) {
        th_add(&hh[0], (uint8_t)(r >> 24));
        th_add(&hh[1], (uint8_t)(r >> 16));
        th_add(&hh[2], (uint8_t)(r >> 8));
        th_add(&hh[3], (uint8_t)r);
      } else {
        acc[0][r >> 24] += (uint32_t)sign;
        acc[1][(r >> 16) & 255] += (uint32_t)sign;
        acc[2][(r >> 8) & 255] += (uint32_t)sign;
        acc[3][r & 255] += (uint32_t)sign;
      }
    }
  }
  return nm;
}

static int pred_choose(const uint32_t *px, uint32_t w, uint32_t h, int bits,
                       int passes, float pmatch, uint32_t *modes) {
  const uint32_t tw = subsz(w, bits), th = subsz(h, bits);
  uint32_t(*acc)[256] = (uint32_t(*)[256])calloc(4 * 256, 4);
  thist *hh = (thist *)calloc(4, sizeof(thist));
  uint32_t *buf = (uint32_t *)malloc(4u << (2 * bits));
  if (!acc || !hh || !buf) {
    free(acc);
    free(hh);
    free(buf);
    return PD_ERR_NOMEM;
  }
  uint32_t atot = 0;
  for (uint32_t ty = 0; ty < th; ty++)
    for (uint32_t tx = 0; tx < tw; tx++) modes[ty * tw + tx] = 0xff000000u;
  for (int pass = 0; pass < passes; pass++) {
    for (uint32_t ty = 0; ty < th; ty++)
      for (uint32_t tx = 0; tx < tw; tx++) {
        uint32_t x0 = tx << bits, y0 = ty << bits;
        uint32_t x1 = x0 + (1u << bits), y1 = y0 + (1u << bits);
        if (x1 > w) x1 = w;
        if (y1 > h) y1 = h;
        uint32_t cnt = (x1 - x0) * (y1 - y0);
        if (pass > 0) {
          int m = (int)(modes[ty * tw + tx] >> 8) & 15;
          atot -= cnt - tile_resid(px, w, x0, x1, y0, y1, m, buf, NULL,
                                   -1, acc, pmatch);
        }
        int best = 0;
        float bc = 3e38f;
        int nmodes = (x0 == 0 && y0 == 0 && x1 == w) || h == 1 ? 1 : 14;
        if (x0 > 0 && y0 > 0 && pass == 0) {
          const uint32_t c0 = px[(size_t)(y0 - 1) * w + x0 - 1];
          uint32_t xe = x1 < w ? x1 + 1 : x1;
          int flat = 1;
          for (uint32_t y = y0 - 1; y < y1 && flat; y++) {
            const uint32_t *row = px + (size_t)y * w;
            for (uint32_t x = x0 - 1; x < xe; x++)
              if (row[x] != c0) {
                flat = 0;
                break;
              }
          }
          if (flat) {
            int lm = (int)(modes[ty * tw + tx - 1] >> 8) & 15;
            int um = (int)(modes[(ty - 1) * tw + tx] >> 8) & 15;
            nmodes = 0;
            best = lm ? lm : um ? um : 1;
          }
        }
        for (int m = 0; m < nmodes; m++) {
          uint32_t nm =
              tile_resid(px, w, x0, x1, y0, y1, m, buf, hh, 0, acc, pmatch);
          float c = pmatch * (float)nm;
          for (int k = 0; k < 4; k++) {
            c += delta_cost(acc[k], atot, hh[k].cnt, hh[k].list, hh[k].n,
                            cnt - nm);
            float ev = 0.94f, z = (float)hh[k].cnt[0];
            for (int q = 1; q < 16; q++) {
              z += ev * (float)(hh[k].cnt[q] + hh[k].cnt[256 - q]);
              ev *= 0.6f;
            }
            c -= g_pzero * z;
            th_clear(&hh[k]);
          }
          const float bias = g_pbias * (float)cnt / 1024.f;
          if (tx && m == (int)((modes[ty * tw + tx - 1] >> 8) & 15))
            c -= bias;
          if (ty && m == (int)((modes[(ty - 1) * tw + tx] >> 8) & 15))
            c -= bias;
          if (c < bc) {
            bc = c;
            best = m;
          }
        }
        modes[ty * tw + tx] = 0xff000000u | (uint32_t)best << 8;
        atot += cnt - tile_resid(px, w, x0, x1, y0, y1, best, buf, NULL, 1,
                                 acc, pmatch);
      }
  }
  free(acc);
  free(hh);
  free(buf);
  return PD_OK;
}

static void pred_apply(const uint32_t *px, uint32_t w, uint32_t h, int bits,
                       const uint32_t *modes, uint32_t *res) {
  const uint32_t tw = subsz(w, bits);
  for (uint32_t x = 0; x < w; x++) res[x] = sub_px(px[x], pred_at(px, w, x, 0, 0));
  for (uint32_t y = 1; y < h; y++) {
    const uint32_t *src = px + (size_t)y * w;
    uint32_t *o = res + (size_t)y * w;
    o[0] = sub_px(src[0], src[-(ptrdiff_t)w]);
    for (uint32_t x = 1; x < w;) {
      uint32_t xe = ((x >> bits) + 1) << bits;
      if (xe > w) xe = w;
      int m = (int)(modes[(y >> bits) * tw + (x >> bits)] >> 8) & 15;
      pred_row(m, src + x, src + x - w, xe - x, o + x);
      for (uint32_t k = x; k < xe; k++) o[k] = sub_px(src[k], o[k]);
      x = xe;
    }
  }
}

/* ---- cross color ---- */
typedef struct {
  const int8_t *g, *r;
  const uint8_t *rr, *bb;
  const uint32_t *cnt;
  uint32_t n, ntot;
  const uint32_t *acc;
  uint32_t atot;
  thist *hh;
  int left, up;
} cctile;

static float cc_finish(const cctile *t, int v, int vl, int vu) {
  thist *hh = t->hh;
  float c = delta_cost(t->acc, t->atot, hh->cnt, hh->list, hh->n, t->ntot);
  float ev = 2.4f, z = 3.f * (float)hh->cnt[0];
  for (int q = 1; q < 16; q++) {
    z += ev * (float)(hh->cnt[q] + hh->cnt[256 - q]);
    ev *= 0.6f;
  }
  c -= g_cczero * z;
  if (v == vl) c -= g_ccbias;
  if (v == vu) c -= g_ccbias;
  if (v == 0) c -= g_ccbias;
  th_clear(hh);
  return c;
}

static float cc_red_cost(const cctile *t, int v) {
  for (uint32_t i = 0; i < t->n; i++)
    th_addn(t->hh, (uint8_t)(t->rr[i] - ct_delta((int8_t)v, t->g[i])),
            t->cnt[i]);
  return cc_finish(t, v, (int8_t)(t->left & 255), (int8_t)(t->up & 255));
}

static float cc_blue_cost(const cctile *t, int g2b, int r2b) {
  for (uint32_t i = 0; i < t->n; i++)
    th_addn(t->hh, (uint8_t)(t->bb[i] - ct_delta((int8_t)g2b, t->g[i]) -
                             ct_delta((int8_t)r2b, t->r[i])),
            t->cnt[i]);
  int lv = (int8_t)(t->left >> 8 & 255), uv = (int8_t)(t->up >> 8 & 255);
  int lr = (int8_t)(t->left >> 16 & 255), ur = (int8_t)(t->up >> 16 & 255);
  float c = cc_finish(t, g2b, lv, uv);
  if (r2b == lr) c -= g_ccbias;
  if (r2b == ur) c -= g_ccbias;
  if (r2b == 0) c -= g_ccbias;
  return c;
}

PD_INLINE int cc_clamp(int v) { return v < -128 ? -128 : v > 127 ? 127 : v; }

static int cc_choose_apply(uint32_t *res, uint32_t w, uint32_t h, int bits,
                           int effort, uint32_t *mult) {
  const uint32_t tw = subsz(w, bits), th = subsz(h, bits);
  const uint32_t ts = 1u << bits;
  int8_t *g = (int8_t *)malloc((size_t)ts * ts);
  int8_t *r = (int8_t *)malloc((size_t)ts * ts);
  uint8_t *rr = (uint8_t *)malloc((size_t)ts * ts);
  uint8_t *bb = (uint8_t *)malloc((size_t)ts * ts);
  uint32_t *cn = (uint32_t *)malloc(4 * (size_t)ts * ts);
  uint32_t *hslot = (uint32_t *)malloc(4 * (size_t)ts * ts);
  size_t hsz = 64;
  while (hsz < 2 * (size_t)ts * ts) hsz *= 2;
  uint32_t *hkey = (uint32_t *)malloc(4 * hsz), *hidx = (uint32_t *)malloc(4 * hsz);
  uint32_t *accr = (uint32_t *)calloc(256, 4), *accb = (uint32_t *)calloc(256, 4);
  thist *hh = (thist *)calloc(1, sizeof(thist));
  int err = PD_ERR_NOMEM;
  static const int8_t dirs[8][2] = {{1, 0},  {-1, 0}, {0, 1},  {0, -1},
                                    {1, 1},  {1, -1}, {-1, 1}, {-1, -1}};
  static const int deltas[7] = {16, 16, 8, 4, 2, 2, 2};
  if (!g || !r || !rr || !bb || !accr || !accb || !hh || !cn || !hkey ||
      !hidx || !hslot)
    goto done;
  memset(hkey, 0xff, 4 * hsz);
  uint32_t atot = 0;
  for (uint32_t ty = 0; ty < th; ty++)
    for (uint32_t tx = 0; tx < tw; tx++) {
      uint32_t x0 = tx << bits, y0 = ty << bits;
      uint32_t x1 = x0 + ts > w ? w : x0 + ts, y1 = y0 + ts > h ? h : y0 + ts;
      cctile t = {g, r, rr, bb, cn, 0, 0, accr, atot, hh, 0, 0};
      t.left = tx ? (int)mult[ty * tw + tx - 1] : 0;
      t.up = ty ? (int)mult[(ty - 1) * tw + tx] : 0;
      for (uint32_t y = y0; y < y1; y++)
        for (uint32_t x = x0; x < x1; x++) {
          uint32_t p = res[(size_t)y * w + x] & 0xffffffu;
          size_t hv = ((p * 0x9e3779b1u) >> 8) & (hsz - 1);
          while (hkey[hv] != 0xffffffffu && hkey[hv] != p)
            hv = (hv + 1) & (hsz - 1);
          if (hkey[hv] == p) {
            cn[hidx[hv]]++;
          } else {
            hkey[hv] = p;
            hidx[hv] = t.n;
            hslot[t.n] = (uint32_t)hv;
            g[t.n] = (int8_t)(p >> 8);
            r[t.n] = (int8_t)(p >> 16);
            rr[t.n] = (uint8_t)(p >> 16);
            bb[t.n] = (uint8_t)p;
            cn[t.n] = 1;
            t.n++;
          }
          t.ntot++;
        }
      for (uint32_t i = 0; i < t.n; i++) hkey[hslot[i]] = 0xffffffffu;
      int g2r = 0;
      float bc = cc_red_cost(&t, 0);
      const int riters = effort >= 5 ? 6 : 4;
      for (int it = 0; it < riters; it++) {
        int d = 32 >> it;
        int base = g2r;
        for (int k = -1; k <= 1; k += 2) {
          int v = cc_clamp(base + k * d);
          float c = cc_red_cost(&t, v);
          if (c < bc) {
            bc = c;
            g2r = v;
          }
        }
      }
      t.acc = accb;
      int g2b = 0, r2b = 0;
      bc = cc_blue_cost(&t, 0, 0);
      const int biters = effort >= 5 ? 7 : 4, ndirs = effort >= 7 ? 8 : 4;
      for (int it = 0; it < biters; it++) {
        int d = deltas[it];
        int bg = g2b, br = r2b;
        for (int a = 0; a < ndirs; a++) {
          int vg = cc_clamp(bg + dirs[a][0] * d);
          int vr = cc_clamp(br + dirs[a][1] * d);
          float c = cc_blue_cost(&t, vg, vr);
          if (c < bc) {
            bc = c;
            g2b = vg;
            r2b = vr;
          }
        }
        if (d == 2 && g2b == 0 && r2b == 0) break;
      }
      mult[ty * tw + tx] = 0xff000000u | (uint32_t)(uint8_t)r2b << 16 |
                           (uint32_t)(uint8_t)g2b << 8 | (uint8_t)g2r;
      for (uint32_t y = y0; y < y1; y++)
        for (uint32_t x = x0; x < x1; x++) {
          uint32_t p = res[(size_t)y * w + x];
          int8_t gg = (int8_t)(p >> 8), r0 = (int8_t)(p >> 16);
          int nr = ((int)((p >> 16) & 255) - ct_delta((int8_t)g2r, gg)) & 255;
          int nb = ((int)(p & 255) - ct_delta((int8_t)g2b, gg) -
                    ct_delta((int8_t)r2b, r0)) & 255;
          res[(size_t)y * w + x] =
              (p & 0xff00ff00u) | (uint32_t)nr << 16 | (uint32_t)nb;
          accr[nr]++;
          accb[nb]++;
        }
      atot += t.ntot;
    }
  err = PD_OK;
done:
  free(g);
  free(r);
  free(rr);
  free(bb);
  free(cn);
  free(hslot);
  free(hkey);
  free(hidx);
  free(accr);
  free(accb);
  free(hh);
  return err;
}

/* Picks the cross-color tile size by residual entropy plus side cost. */
static int cc_auto(const uint32_t *res, uint32_t w, uint32_t h, int effort,
                   int *out) {
  static const int cand_hi[5] = {3, 4, 5, 6, 9}, cand_lo[3] = {3, 5, 9};
  const int *cand = effort >= 8 ? cand_hi : cand_lo;
  const int ncand = effort >= 8 ? 5 : 3;
  size_t n = (size_t)w * h;
  uint32_t *tmp = (uint32_t *)malloc(4 * n);
  uint32_t *side = (uint32_t *)malloc(4 * (size_t)subsz(w, 3) * subsz(h, 3));
  uint32_t *hs = (uint32_t *)malloc(4 * 512);
  if (!tmp || !side || !hs) {
    free(tmp);
    free(side);
    free(hs);
    return PD_ERR_NOMEM;
  }
  float best = 3e38f;
  int bb = 0, err = PD_OK;
  {
    uint32_t r0 = res[0] & 0x00ff00ffu;
    size_t i = 0;
    while (i < n && (res[i] & 0x00ff00ffu) == r0) i++;
    if (i == n) {
      free(tmp);
      free(side);
      free(hs);
      *out = 0;
      return PD_OK;
    }
  }
  for (int k = 0; k < ncand; k++) {
    int b = cand[k];
    if (b > 3 && subsz(w, b - 1) == 1 && subsz(h, b - 1) == 1) break;
    memcpy(tmp, res, 4 * n);
    err = cc_choose_apply(tmp, w, h, b, effort, side);
    if (err) break;
    memset(hs, 0, 4 * 512);
    size_t nm = 0;
    for (size_t i = 0; i < n; i++) {
      uint32_t v = tmp[i];
      if ((i % w && v == tmp[i - 1]) || (i >= w && v == tmp[i - w])) {
        nm++;
        continue;
      }
      hs[(v >> 16) & 255]++;
      hs[256 + (v & 255)]++;
    }
    bw_t cw = {0};
    err = enc_stream(side, subsz(w, b), subsz(h, b), 0, &kSubParams, &cw);
    if (err) break;
    float c = cnt_cost_exact(hs, 256) + cnt_cost_exact(hs + 256, 256) +
              (float)cw.bits +
              0.5f * (float)nm;
    if (c < best) {
      best = c;
      bb = b;
    }
  }
  free(tmp);
  free(side);
  free(hs);
  *out = bb;
  return err;
}

/* ---- palette ---- */
static int palette_build(const uint32_t *px, size_t n, uint32_t *pal) {
  uint32_t keys[1024];
  uint8_t used[1024];
  memset(used, 0, sizeof(used));
  int np = 0;
  uint32_t last = ~px[0];
  for (size_t i = 0; i < n; i++) {
    uint32_t c = px[i];
    if (c == last) continue;
    last = c;
    uint32_t hv = (c * 0x9e3779b1u) >> 22;
    while (used[hv] && keys[hv] != c) hv = (hv + 1) & 1023;
    if (used[hv]) continue;
    if (np == 256) return 0;
    used[hv] = 1;
    keys[hv] = c;
    pal[np++] = c;
  }
  return np;
}

static int cmp_u32(const void *a, const void *b) {
  uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
  return x < y ? -1 : x > y;
}

static int color_dist(uint32_t a, uint32_t b) {
  int d = 0;
  for (int s = 0; s < 32; s += 8) d += abs((int)(a >> s & 255) - (int)(b >> s & 255));
  return d;
}

/* order 0: ascending value; 1: greedy nearest-neighbour chain. */
static void palette_order(uint32_t *pal, int np, int order) {
  qsort(pal, (size_t)np, 4, cmp_u32);
  if (order == 1 && np > 2) {
    uint32_t out[256];
    uint8_t done[256] = {0};
    int cur = 0;
    for (int i = 1; i < np; i++)
      if (color_dist(pal[i], 0) < color_dist(pal[cur], 0)) cur = i;
    for (int k = 0; k < np; k++) {
      out[k] = pal[cur];
      done[cur] = 1;
      int nb = -1, bd = 1 << 30;
      for (int i = 0; i < np; i++)
        if (!done[i]) {
          int d = color_dist(pal[i], pal[cur]);
          if (d < bd) {
            bd = d;
            nb = i;
          }
        }
      cur = nb;
    }
    memcpy(pal, out, 4 * (size_t)np);
  }
}

static int pal_index(const uint32_t *pal, int np, uint32_t c) {
  int lo = 0, hi = np - 1;
  while (lo < hi) {
    int mid = (lo + hi) >> 1;
    if (pal[mid] < c)
      lo = mid + 1;
    else
      hi = mid;
  }
  return lo;
}

/* Zeng-style reordering: colors that touch often get nearby indices. */
static int palette_zeng(const uint32_t *px, uint32_t w, uint32_t h,
                        uint32_t *pal, int np) {
  if (np <= 2) return PD_OK;
  qsort(pal, (size_t)np, 4, cmp_u32);
  uint32_t *co = (uint32_t *)calloc((size_t)np * np, 4);
  if (!co) return PD_ERR_NOMEM;
  int prev_up = -1;
  uint32_t lastc = ~px[0];
  int li = 0;
  int *rowi = (int *)malloc(sizeof(int) * w);
  if (!rowi) {
    free(co);
    return PD_ERR_NOMEM;
  }
  for (uint32_t y = 0; y < h; y++) {
    for (uint32_t x = 0; x < w; x++) {
      uint32_t c = px[(size_t)y * w + x];
      if (c != lastc) {
        li = pal_index(pal, np, c);
        lastc = c;
      }
      if (x > 0 && rowi[x - 1] != li) {
        co[li * np + rowi[x - 1]]++;
        co[rowi[x - 1] * np + li]++;
      }
      if (y > 0) {
        prev_up = rowi[x];
        if (prev_up != li) {
          co[li * np + prev_up]++;
          co[prev_up * np + li]++;
        }
      }
      if (x > 0) rowi[x - 1] = (int)(rowi[x - 1]);
      rowi[x] = y > 0 && x > 0 ? rowi[x] : rowi[x];
      rowi[x] = li;
    }
  }
  free(rowi);
  int order[256], used[256] = {0}, L = 0;
  uint32_t bm = 0;
  int bi = 0, bj = 1;
  for (int i = 0; i < np; i++)
    for (int j = i + 1; j < np; j++)
      if (co[i * np + j] > bm) {
        bm = co[i * np + j];
        bi = i;
        bj = j;
      }
  int lo = 256, hi = 257;
  int buf[514];
  uint64_t sum[256];
  buf[lo] = bi;
  buf[hi] = bj;
  used[bi] = used[bj] = 1;
  L = 2;
  for (int k = 0; k < np; k++)
    sum[k] = (uint64_t)co[k * np + bi] + co[k * np + bj];
  while (L < np) {
    int bk = -1;
    for (int k = 0; k < np; k++)
      if (!used[k] && (bk < 0 || sum[k] > sum[bk])) bk = k;
    int64_t delta = 0;
    for (int j = 0; j < L; j++)
      delta += (int64_t)(L - 1 - 2 * j) * co[bk * np + buf[lo + j]];
    if (delta > 0)
      buf[--lo] = bk;
    else
      buf[++hi] = bk;
    used[bk] = 1;
    L++;
    for (int k = 0; k < np; k++) sum[k] += co[k * np + bk];
  }
  for (int i = 0; i < np; i++) order[i] = buf[lo + i];
  uint32_t out[256];
  for (int i = 0; i < np; i++) out[i] = pal[order[i]];
  memcpy(pal, out, 4 * (size_t)np);
  free(co);
  return PD_OK;
}

static int palette_bits(int np) {
  return np <= 2 ? 3 : np <= 4 ? 2 : np <= 16 ? 1 : 0;
}

static void palette_apply(const uint32_t *px, uint32_t w, uint32_t h,
                          const uint32_t *pal, int np, uint32_t *out) {
  uint32_t keys[1024];
  uint8_t used[1024], idx[1024];
  memset(used, 0, sizeof(used));
  for (int i = 0; i < np; i++) {
    uint32_t hv = (pal[i] * 0x9e3779b1u) >> 22;
    while (used[hv]) hv = (hv + 1) & 1023;
    used[hv] = 1;
    keys[hv] = pal[i];
    idx[hv] = (uint8_t)i;
  }
  int bits = palette_bits(np), bpp = 8 >> bits;
  uint32_t ow = subsz(w, bits);
  uint32_t last = ~px[0], li = 0;
  for (uint32_t y = 0; y < h; y++) {
    uint32_t *o = out + (size_t)y * ow;
    for (uint32_t x = 0; x < ow; x++) o[x] = 0;
    for (uint32_t x = 0; x < w; x++) {
      uint32_t c = px[(size_t)y * w + x];
      if (c != last) {
        uint32_t hv = (c * 0x9e3779b1u) >> 22;
        while (keys[hv] != c || !used[hv]) hv = (hv + 1) & 1023;
        last = c;
        li = idx[hv];
      }
      o[x >> bits] |= li << ((x & ((1u << bits) - 1)) * (uint32_t)bpp);
    }
    for (uint32_t x = 0; x < ow; x++) o[x] = 0xff000000u | o[x] << 8;
  }
}

/* ---- VP8L encoder: configurations and top level ---- */

typedef struct {
  int pal_order; /* -1: no palette */
  int sg, pbits, cbits;
  sparams sp;
  int effort;
} cfg_t;

typedef struct {
  const uint32_t *argb;
  uint32_t w, h;
  int alpha;
  const uint32_t *pal;
  int np;
  const cfg_t *cfg;
  pd_buf *outs;
  int *errs;
} job_t;

static int encode_cfg(const uint32_t *argb, uint32_t w, uint32_t h, int alpha,
                      const uint32_t *pal0, int np, const cfg_t *c,
                      pd_buf *out) {
  bw_t bw = {0};
  bw.b = out;
  int err = PD_OK;
  size_t n = (size_t)w * h;
  uint32_t *img = (uint32_t *)malloc(4 * n), *tmp = NULL, *side = NULL;
  if (!img) return PD_ERR_NOMEM;
  bw_put(&bw, 0x2f, 8);
  bw_put(&bw, w - 1, 14);
  bw_put(&bw, h - 1, 14);
  bw_put(&bw, (uint32_t)alpha, 1);
  bw_put(&bw, 0, 3);
  uint32_t cw = w;
  if (c->pal_order >= 0 && np > 0) {
    uint32_t pal[256], pd[256];
    memcpy(pal, pal0, 4 * (size_t)np);
    if (c->pal_order == 2)
      err = palette_zeng(argb, w, h, pal, np);
    else
      palette_order(pal, np, c->pal_order);
    if (err) goto done;
    bw_put(&bw, 1, 1);
    bw_put(&bw, 3, 2);
    bw_put(&bw, (uint32_t)np - 1, 8);
    pd[0] = pal[0];
    for (int i = 1; i < np; i++) pd[i] = sub_px(pal[i], pal[i - 1]);
    err = enc_stream(pd, (uint32_t)np, 1, 0, &kSubParams, &bw);
    if (err) goto done;
    palette_apply(argb, w, h, pal, np, img);
    cw = subsz(w, palette_bits(np));
  } else {
    memcpy(img, argb, 4 * n);
  }
  n = (size_t)cw * h;
  if (c->sg) {
    bw_put(&bw, 1, 1);
    bw_put(&bw, 2, 2);
    for (size_t i = 0; i < n; i++) {
      uint32_t a = img[i], g = (a >> 8) & 255;
      img[i] = (a & 0xff00ff00u) |
               (((a | 0xff00ff00u) - (g << 16 | g)) & 0x00ff00ffu);
    }
  }
  if (c->pbits) {
    uint32_t tw = subsz(cw, c->pbits), th = subsz(h, c->pbits);
    side = (uint32_t *)malloc(4 * (size_t)tw * th);
    tmp = (uint32_t *)malloc(4 * n);
    if (!side || !tmp) {
      err = PD_ERR_NOMEM;
      goto done;
    }
    float pm = c->pal_order >= 0 ? -1.f : g_pmatch;
    err = pred_choose(img, cw, h, c->pbits, c->effort >= 7 ? 2 : 1, pm, side);
    if (err) goto done;
    pred_apply(img, cw, h, c->pbits, side, tmp);
    uint32_t *sw = img;
    img = tmp;
    tmp = sw;
    bw_put(&bw, 1, 1);
    bw_put(&bw, 0, 2);
    bw_put(&bw, (uint32_t)c->pbits - 2, 3);
    err = enc_stream(side, tw, th, 0, &kSubParams, &bw);
    if (err) goto done;
    free(side);
    side = NULL;
  }
  int cbits = c->cbits;
  if (cbits < 0) {
    err = cc_auto(img, cw, h, c->effort, &cbits);
    if (err) goto done;
  }
  if (cbits) {
    uint32_t tw = subsz(cw, cbits), th = subsz(h, cbits);
    side = (uint32_t *)malloc(4 * (size_t)tw * th);
    if (!side) {
      err = PD_ERR_NOMEM;
      goto done;
    }
    err = cc_choose_apply(img, cw, h, cbits, c->effort, side);
    if (err) goto done;
    bw_put(&bw, 1, 1);
    bw_put(&bw, 1, 2);
    bw_put(&bw, (uint32_t)cbits - 2, 3);
    err = enc_stream(side, tw, th, 0, &kSubParams, &bw);
    if (err) goto done;
  }
  bw_put(&bw, 0, 1);
  err = enc_stream(img, cw, h, 1, &c->sp, &bw);
  bw_flush(&bw);
  if (bw.err) err = PD_ERR_NOMEM;
done:
  free(img);
  free(tmp);
  free(side);
  return err;
}

static void job_run(void *ctx, int i) {
  job_t *j = (job_t *)ctx;
  j->errs[i] = encode_cfg(j->argb, j->w, j->h, j->alpha, j->pal, j->np,
                          &j->cfg[i], &j->outs[i]);
}

static sparams effort_params(int e, uint32_t w) {
  sparams s;
  static const int iters[10] = {8, 12, 16, 16, 20, 20, 24, 64, 128, 256};
  s.iters = iters[e];
  s.window = e < 3 ? w * 32 : e < 5 ? w * 256 : MAX_DIST;
  s.cap = e < 6 ? 16 : e < 8 ? 32 : 64;
  s.dp_iters = e < 2 ? 0 : e < 5 ? 1 : e < 7 ? 2 : e < 9 ? 3 : 4;
  s.cache_max = e < 1 ? 0 : 10;
  s.hb_lo = e < 2 ? 0 : e < 5 ? 4 : e < 7 ? 3 : 2;
  s.hb_hi = e < 2 ? 0 : e < 5 ? 4 : e < 7 ? 5 : 6;
  s.max_clusters = e < 5 ? 32 : e < 8 ? 64 : 128;
  s.refine = e < 4 ? 0 : e < 8 ? 2 : 4;
  s.cache_tries = e < 5 ? 1 : e < 8 ? 2 : 3;
  return s;
}

/* Entropy of raw, subtract-green, predicted and predicted+SG pixels. */
static int analyze(const uint32_t *px, uint32_t w, uint32_t h, float *ent) {
  uint32_t(*hs)[256] = (uint32_t(*)[256])calloc(6 * 4 * 256, 4);
  if (!hs) return PD_ERR_NOMEM;
  const uint32_t ystep = (size_t)w * h > 524288 ? 4 : (size_t)w * h > 131072 ? 2 : 1;
  for (uint32_t y = 0; y < h; y += ystep)
    for (uint32_t x = 0; x < w; x++) {
      uint32_t p = px[(size_t)y * w + x];
      uint32_t v[6];
      v[0] = p;
      v[2] = sub_px(p, pred_at(px, w, x, y, 1));
      v[4] = sub_px(p, pred_at(px, w, x, y, 7));
      for (int k = 0; k < 6; k += 2) {
        uint32_t q = v[k], g = (q >> 8) & 255;
        v[k + 1] = (q & 0xff00ff00u) |
                   (((q | 0xff00ff00u) - (g << 16 | g)) & 0x00ff00ffu);
      }
      for (int k = 0; k < 6; k++) {
        hs[k * 4 + 0][v[k] >> 24]++;
        hs[k * 4 + 1][(v[k] >> 16) & 255]++;
        hs[k * 4 + 2][(v[k] >> 8) & 255]++;
        hs[k * 4 + 3][v[k] & 255]++;
      }
    }
  size_t rep = 0, cnt = 0;
  for (uint32_t y = 0; y < h; y += ystep)
    for (uint32_t x = 0; x < w; x++) {
      size_t i = (size_t)y * w + x;
      rep += (x && px[i] == px[i - 1]) || (y && px[i] == px[i - w]);
      cnt++;
    }
  ent[4] = (float)rep / (float)cnt;
  float e[6];
  for (int k = 0; k < 6; k++) {
    e[k] = 0;
    for (int c = 0; c < 4; c++) {
      uint32_t tot = 0;
      float sum = 0;
      for (int i = 0; i < 256; i++)
        if (hs[k * 4 + c][i]) {
          tot += hs[k * 4 + c][i];
          sum += fxlog(hs[k * 4 + c][i]);
        }
      e[k] += fxlog(tot) - sum;
    }
  }
  ent[0] = e[0];
  ent[1] = e[1];
  ent[2] = e[2] < e[4] ? e[2] : e[4];
  ent[3] = e[3] < e[5] ? e[3] : e[5];
  free(hs);
  return PD_OK;
}

static int vp8l_encode(const uint32_t *argb, uint32_t w, uint32_t h,
                       const pd_options *o, pd_buf *out) {
  int effort = o ? o->effort : 6;
  if (effort < 0) effort = 0;
  if (effort > 9) effort = 9;
  pthread_once(&g_once, init_tabs);
  size_t n = (size_t)w * h;
  int alpha = 0;
  for (size_t i = 0; i < n; i++)
    if ((argb[i] >> 24) != 255) {
      alpha = 1;
      break;
    }
  uint32_t pal[256];
  int np = palette_build(argb, n, pal);
  cfg_t cf[24];
  int nc = 0;
  sparams sp = effort_params(effort, w);
  int pb = effort < 5 ? 5 : effort < 7 ? 4 : 4;
#define ADD(po, s, p, c)        \
  do {                          \
    cf[nc].pal_order = (po);    \
    cf[nc].sg = (s);            \
    cf[nc].pbits = (p);         \
    cf[nc].cbits = (c);         \
    cf[nc].sp = sp;             \
    cf[nc].effort = effort;     \
    nc++;                       \
  } while (0)
  float ent[5];
  if (analyze(argb, w, h, ent)) return PD_ERR_NOMEM;
  const float bnp = ent[0] < ent[1] ? ent[0] : ent[1];
  const float bp = ent[2] < ent[3] ? ent[2] : ent[3];
  const int use_pred = bp < 0.97f * bnp;
  const float slack = effort >= 6 ? 1.5f : 1.1f;
  const int sgp = ent[3] <= ent[2] * slack, nsgp = ent[2] <= ent[3] * slack;
  const float rep = ent[4];
  const int flat = rep >= 0.85f, small = n <= 65536;
  const int tiny_pal = np > 0 && np <= 4 && effort < 8 && n > 65536;
  const int strong = bp < 0.5f * bnp;
  const int sg_raw = ent[1] < ent[0], sg_pred = ent[3] <= ent[2];
  if (effort < 5) {
    if (np > 16 && !flat && effort >= 3)
      ADD(2, 0, 3, 0);
    else if (np > 0)
      ADD(effort >= 3 ? 2 : 0, 0, 0, 0);
    else if (use_pred && !(flat && effort >= 3 && bnp < 1.3f * bp))
      ADD(-1, sg_pred, pb, effort >= 3 ? -1 : pb + 1);
    else
      ADD(-1, sg_raw, 0, 0);
  } else {
    if (np > 0) {
      ADD(0, 0, 0, 0);
      if (np > 2) ADD(2, 0, 0, 0);
      if (np > 16 && (!flat || effort >= 7)) ADD(2, 0, 3, 0);
      if (effort >= 7) {
        ADD(1, 0, 0, 0);
        if (np > 16) ADD(2, 0, 4, 0);
        if (np > 16) ADD(2, 0, 2, 0);
      }
    }
    if ((flat || small || effort >= 7) && !tiny_pal) {
      ADD(-1, 0, 0, 0);
      if (sg_raw) ADD(-1, 1, 0, 0);
    }
    if (use_pred && !tiny_pal &&
        (np == 0 || !flat || strong || small || effort >= 7)) {
      if (np > 0 && effort < 7 && !small) {
        ADD(-1, sg_pred, pb, -1);
      } else {
        if (sgp) ADD(-1, 1, pb, -1);
        if (nsgp) ADD(-1, 0, pb, -1);
      }
      if (effort >= 7) {
        if (sgp) ADD(-1, 1, 3, -1);
        if (sgp) ADD(-1, 1, 5, -1);
        if (nsgp) ADD(-1, 0, 3, -1);
      }
    } else if (!flat && !small && sg_raw && effort < 7) {
      ADD(-1, 1, 0, 0);
    }
  }
  if (nc == 0) ADD(-1, sg_raw, 0, 0);
#undef ADD
  pd_buf *outs = (pd_buf *)calloc((size_t)nc, sizeof(pd_buf));
  int *errs = (int *)calloc((size_t)nc, sizeof(int));
  if (!outs || !errs) {
    free(outs);
    free(errs);
    return PD_ERR_NOMEM;
  }
  job_t job = {argb, w, h, alpha, pal, np, cf, outs, errs};
  pd_parallel_for(nc, o ? o->threads : 0, job_run, &job);
  int best = -1, err = PD_ERR_NOMEM;
  for (int i = 0; i < nc; i++) {
    if (errs[i]) {
      err = errs[i];
      continue;
    }
    if (best < 0 || outs[i].n < outs[best].n) best = i;
  }
  if (best >= 0) {
    err = pd_buf_put(out, outs[best].p, outs[best].n);
  }
  for (int i = 0; i < nc; i++) pd_buf_free(&outs[i]);
  free(outs);
  free(errs);
  return err;
}

/* ---- VP8 (lossy) encoder ---- */

static float g_bitc[256][2];
static uint8_t g_bm_node[10][9], g_bm_bit[10][9], g_bm_len[10];

static void bm_paths(int i, int depth, uint8_t *nodes, uint8_t *bits) {
  for (int b = 0; b < 2; b++) {
    nodes[depth] = (uint8_t)i;
    bits[depth] = (uint8_t)b;
    int nx = kBmodeTree[i + b];
    if (nx <= 0) {
      int m = -nx;
      memcpy(g_bm_node[m], nodes, (size_t)depth + 1);
      memcpy(g_bm_bit[m], bits, (size_t)depth + 1);
      g_bm_len[m] = (uint8_t)(depth + 1);
    } else {
      bm_paths(nx, depth + 1, nodes, bits);
    }
  }
}

static void init_level_tabs(void);
static void init_bmode_bits(void);

static void init_vp8_tabs(void) {
  for (int p = 0; p < 256; p++) {
    double q = p ? p / 256.0 : 0.5 / 256;
    g_bitc[p][0] = (float)-pd_log2(q);
    g_bitc[p][1] = (float)-pd_log2(1.0 - (p ? p / 256.0 : 0.5 / 256));
  }
  uint8_t nodes[9], bits[9];
  bm_paths(0, 0, nodes, bits);
  init_level_tabs();
  init_bmode_bits();
}
static pthread_once_t g_vonce = PTHREAD_ONCE_INIT;

/* Boolean encoder of RFC 6386 section 7.3. */
typedef struct {
  pd_buf *b;
  uint32_t range, bottom;
  int bit_count, err;
} vbw;

static void vbw_init(vbw *e, pd_buf *b) {
  e->b = b;
  e->range = 255;
  e->bottom = 0;
  e->bit_count = 24;
  e->err = 0;
}

static void vbw_carry(vbw *e) {
  size_t i = e->b->n;
  while (i > 0 && e->b->p[i - 1] == 255) e->b->p[--i] = 0;
  if (i > 0) e->b->p[i - 1]++;
}

static void vbw_put(vbw *e, int prob, int bit) {
  uint32_t split = 1 + (((e->range - 1) * (uint32_t)prob) >> 8);
  if (bit) {
    e->bottom += split;
    e->range -= split;
  } else {
    e->range = split;
  }
  int shift = __builtin_clz(e->range) - 24;
  e->range <<= shift;
  while (shift) {
    int k = shift < e->bit_count ? shift : e->bit_count;
    if (e->bottom >> (32 - k)) vbw_carry(e);
    e->bottom <<= k;
    shift -= k;
    if (!(e->bit_count -= k)) {
      if (pd_buf_u8(e->b, (uint8_t)(e->bottom >> 24))) e->err = 1;
      e->bottom &= (1u << 24) - 1;
      e->bit_count = 8;
    }
  }
}

static void vbw_lit(vbw *e, uint32_t v, int n) {
  while (n--) vbw_put(e, 128, (int)(v >> n) & 1);
}

static void vbw_signed(vbw *e, int v, int n) {
  vbw_lit(e, (uint32_t)abs(v), n);
  vbw_put(e, 128, v < 0);
}

static void vbw_flush(vbw *e) {
  int c = e->bit_count;
  uint32_t v = e->bottom;
  if (c < 32 && (v & (1u << (32 - c)))) vbw_carry(e);
  v <<= c & 7;
  c >>= 3;
  while (--c >= 0) v <<= 8;
  for (c = 0; c < 4; c++) {
    if (pd_buf_u8(e->b, (uint8_t)(v >> 24))) e->err = 1;
    v <<= 8;
  }
}

/* ---- transforms (inverse ones are the decoder's) ---- */
typedef int32_t v4i __attribute__((vector_size(16)));
typedef int16_t v8s __attribute__((vector_size(16)));
typedef uint16_t v8u __attribute__((vector_size(16)));
typedef int32_t v8i __attribute__((vector_size(32)));
typedef uint32_t v8w __attribute__((vector_size(32)));
typedef uint8_t v4b __attribute__((vector_size(4)));
typedef uint8_t v8b __attribute__((vector_size(8)));

#if defined(__clang__) || __GNUC__ >= 12
#define SHUF4(a, b, ...) __builtin_shufflevector(a, b, __VA_ARGS__)
#define SHUF8(a, b, ...) __builtin_shufflevector(a, b, __VA_ARGS__)
#else
#define SHUF4(a, b, ...) __builtin_shuffle(a, b, (v4i){__VA_ARGS__})
#define SHUF8(a, b, ...) __builtin_shuffle(a, b, (v8s){__VA_ARGS__})
#endif

/* the low halves of eight 32-bit lanes */
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define LOW16 0, 2, 4, 6, 8, 10, 12, 14
#else
#define LOW16 1, 3, 5, 7, 9, 11, 13, 15
#endif

#define TRANSPOSE4(r)                       \
  do {                                      \
    v4i t0 = SHUF4(r[0], r[1], 0, 4, 1, 5); \
    v4i t1 = SHUF4(r[2], r[3], 0, 4, 1, 5); \
    v4i t2 = SHUF4(r[0], r[1], 2, 6, 3, 7); \
    v4i t3 = SHUF4(r[2], r[3], 2, 6, 3, 7); \
    r[0] = SHUF4(t0, t1, 0, 1, 4, 5);       \
    r[1] = SHUF4(t0, t1, 2, 3, 6, 7);       \
    r[2] = SHUF4(t2, t3, 0, 1, 4, 5);       \
    r[3] = SHUF4(t2, t3, 2, 3, 6, 7);       \
  } while (0)

PD_INLINE v4i ld4(const uint8_t *p) {
  v4b b;
  memcpy(&b, p, 4);
  return __builtin_convertvector(b, v4i);
}

static void fdct4(const uint8_t *src, int ss, const uint8_t *ref, int16_t *out) {
  v4i r[4];
  for (int i = 0; i < 4; i++) r[i] = ld4(src + i * ss) - ld4(ref + i * BPS);
  TRANSPOSE4(r);
  v4i a0 = r[0] + r[3], a1 = r[1] + r[2], a2 = r[1] - r[2], a3 = r[0] - r[3];
  r[0] = (a0 + a1) * 8;
  r[1] = (a2 * 2217 + a3 * 5352 + 1812) >> 9;
  r[2] = (a0 - a1) * 8;
  r[3] = (a3 * 2217 - a2 * 5352 + 937) >> 9;
  TRANSPOSE4(r);
  a0 = r[0] + r[3], a1 = r[1] + r[2], a2 = r[1] - r[2], a3 = r[0] - r[3];
  r[0] = (a0 + a1 + 7) >> 4;
  /* a true lane is -1, hence the minus */
  r[1] = ((a2 * 2217 + a3 * 5352 + 12000) >> 16) - (v4i)(a3 != 0);
  r[2] = (a0 - a1 + 7) >> 4;
  r[3] = (a3 * 2217 - a2 * 5352 + 51000) >> 16;
  /* whole vectors: quant_blk() reads them back at once */
  v8s o[2] = {SHUF8((v8s)r[0], (v8s)r[1], LOW16),
              SHUF8((v8s)r[2], (v8s)r[3], LOW16)};
  memcpy(out, o, 32);
}

/* idct_add() in 32 bits, which the encoder's own coefficients never exceed. */
static void idct_enc(const int16_t *in, const uint8_t *ref, uint8_t *dst) {
#define M1(a) (((a) * 20091 >> 16) + (a))
#define M2(a) ((a) * 35468 >> 16)
  v4i r[4];
  for (int i = 0; i < 4; i++)
    r[i] = (v4i){in[i * 4], in[i * 4 + 1], in[i * 4 + 2], in[i * 4 + 3]};
  for (int pass = 0; pass < 2; pass++) {
    v4i dc = pass ? r[0] + 4 : r[0];
    v4i a = dc + r[2], b = dc - r[2];
    v4i c = M2(r[1]) - M1(r[3]), d = M1(r[1]) + M2(r[3]);
    r[0] = a + d;
    r[1] = b + c;
    r[2] = b - c;
    r[3] = a - d;
    TRANSPOSE4(r);
  }
#undef M1
#undef M2
  for (int i = 0; i < 4; i++) {
    v4i v = ld4(ref + i * BPS) + (r[i] >> 3);
    v &= ~(v >> 31);
    v4i over = v > 255;
    v = (v & ~over) | (over & 255);
    v4b o = __builtin_convertvector(v, v4b);
    memcpy(dst + i * BPS, &o, 4);
  }
}

/* Forward Walsh-Hadamard: M * in * M / 2, M being the decoder's butterfly. */
static void fwht4(const int16_t *in, int16_t *out) {
  int t[16];
  for (int i = 0; i < 4; i++) {
    int a0 = in[i * 4], a1 = in[i * 4 + 1], a2 = in[i * 4 + 2];
    int a3 = in[i * 4 + 3];
    t[i * 4 + 0] = a0 + a1 + a2 + a3;
    t[i * 4 + 1] = a0 + a1 - a2 - a3;
    t[i * 4 + 2] = a0 - a1 - a2 + a3;
    t[i * 4 + 3] = a0 - a1 + a2 - a3;
  }
  for (int k = 0; k < 4; k++) {
    int b0 = t[k], b1 = t[4 + k], b2 = t[8 + k], b3 = t[12 + k];
    int v[4] = {b0 + b1 + b2 + b3, b0 + b1 - b2 - b3, b0 - b1 - b2 + b3,
                b0 - b1 + b2 - b3};
    for (int j = 0; j < 4; j++)
      out[j * 4 + k] = (int16_t)(v[j] >= 0 ? (v[j] + 1) >> 1 : -((1 - v[j]) >> 1));
  }
}

typedef struct {
  int q[3][2];
  int iq[3][2];
  int bias[3][2];
  float lam16, lam4, lamuv;
  int qi;
  /* the same steps laid out per raster coefficient */
  uint16_t vbias[3][16];
  uint32_t viq[3][16];
  int16_t vq[3][16];
} vqm;

/* Quantizes raster coefficients into zigzag levels and dequantized raster
 * values; returns the last non-zero zigzag index or -1. */
static int quant_blk(const int16_t *in, int first, const vqm *Q, int t,
                     int16_t *lev, int16_t *deq) {
  v8s r[2];
  for (int k = 0; k < 2; k++) {
    v8s c, q;
    v8u bias;
    v8w iq;
    memcpy(&c, in + k * 8, 16);
    memcpy(&q, Q->vq[t] + k * 8, 16);
    memcpy(&bias, Q->vbias[t] + k * 8, 16);
    memcpy(&iq, Q->viq[t] + k * 8, 32);
    v8s neg = c >> 15;
    v8u a = (v8u)((c ^ neg) - neg) + bias;
    v8w m = __builtin_convertvector(a, v8w) * iq >> 16;
    v8s l = __builtin_convertvector(m, v8s);
    v8s over = l > 2047;
    l = (l & ~over) | (over & 2047);
    l = (l ^ neg) - neg;
    if (!k) l &= (v8s){(int16_t)-!first, -1, -1, -1, -1, -1, -1, -1};
    r[k] = l;
    l *= q;
    memcpy(deq + k * 8, &l, 16);
  }
  v8s z0 = SHUF8(r[0], r[1], 0, 1, 4, 8, 5, 2, 3, 6);
  v8s z1 = SHUF8(r[0], r[1], 9, 12, 13, 10, 7, 11, 14, 15);
  memcpy(lev, &z0, 16);
  memcpy(lev + 8, &z1, 16);
  /* one byte per level; the arithmetic avoids branches nobody can predict */
  v8b n0 = __builtin_convertvector(z0 != 0, v8b);
  v8b n1 = __builtin_convertvector(z1 != 0, v8b);
  uint64_t w0, w1;
  memcpy(&w0, &n0, 8);
  memcpy(&w1, &n1, 8);
#if __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
  w0 = __builtin_bswap64(w0);
  w1 = __builtin_bswap64(w1);
#endif
  int base = w1 ? 15 : 7;
  uint64_t w = w1 ? w1 : w0;
  return w ? base - (__builtin_clzll(w) >> 3) : -1;
}

/* ---- token cost / statistics / writing share one walker ---- */
/* Whole 1/256 bits, so sums may be regrouped. A block cannot
 * end after a zero, which makes CT_RUN levels cheaper. */
#define CT_LEVELS 20
/* the last three are classes, whose extra bits are in g_lextra */
#define CT_SPAN (CT_LEVELS + 4)
#define CT_END 0
#define CT_OPEN 1
#define CT_RUN (CT_OPEN + CT_SPAN)
#define CT_N (CT_RUN + CT_SPAN)
#define COST_BIT (1.f / 256)
typedef uint16_t vctab[4][8][3][CT_N];

typedef struct {
  int op; /* 0 cost, 1 statistics, 2 write */
  float cost;
  vbw *bw;
  uint32_t (*st)[2];
  const uint8_t *pbase;
  const uint8_t (*prob)[8][3][11];
  const vctab *ct;
} tsink;

#define NO_LIMIT 3e38f
#define LMAX 2048
static uint8_t g_lidx[LMAX + 1];
static float g_lfix[LMAX + 1];
static uint16_t g_lextra[LMAX + 1];

static uint16_t to_cost(float bits) { return (uint16_t)(bits * 256 + 0.5f); }

static void init_level_tabs(void) {
  for (int v = 1; v <= LMAX; v++) {
    float fx = 0;
    int idx;
    if (v <= 4) {
      idx = v - 1;
    } else if (v <= 6) {
      idx = 4;
      fx = g_bitc[159][v == 6];
    } else if (v <= 10) {
      idx = 5;
      fx = g_bitc[165][(v - 7) >> 1] + g_bitc[145][(v - 7) & 1];
    } else {
      int cat = v < 19 ? 0 : v < 35 ? 1 : v < 67 ? 2 : 3;
      idx = 6 + cat;
      int ex = v - (3 + (8 << cat)), L = 0;
      const uint8_t *tb = kCat3456[cat];
      while (tb[L]) L++;
      for (int i = 0; i < L; i++) fx += g_bitc[tb[i]][(ex >> (L - 1 - i)) & 1];
    }
    g_lidx[v] = (uint8_t)idx;
    g_lfix[v] = fx;
    g_lextra[v] = to_cost(fx);
  }
}

static void venc_costs(const uint8_t (*prob)[8][3][11], vctab *ct) {
  for (int t = 0; t < 4; t++)
    for (int b = 0; b < 8; b++)
      for (int c = 0; c < 3; c++) {
        const uint8_t *p = prob[t][b][c];
        uint16_t *o = (*ct)[t][b][c];
        float lv[10];
#define B(k, bit) g_bitc[p[k]][bit]
        float big = B(1, 1) + B(2, 1);
        lv[0] = B(1, 1) + B(2, 0);
        lv[1] = big + B(3, 0) + B(4, 0);
        lv[2] = big + B(3, 0) + B(4, 1) + B(5, 0);
        lv[3] = big + B(3, 0) + B(4, 1) + B(5, 1);
        lv[4] = big + B(3, 1) + B(6, 0) + B(7, 0);
        lv[5] = big + B(3, 1) + B(6, 0) + B(7, 1);
        for (int cat = 0; cat < 4; cat++)
          lv[6 + cat] = big + B(3, 1) + B(6, 1) + B(8, cat >> 1) +
                        B(9 + (cat >> 1), cat & 1);
        o[CT_END] = to_cost(B(0, 0));
        for (int v = 0; v < CT_SPAN; v++) {
          float f = v > CT_LEVELS ? lv[v - CT_LEVELS + 6] + 1
                    : v           ? lv[g_lidx[v]] + g_lfix[v] + 1
                                  : B(1, 0);
          o[CT_RUN + v] = to_cost(f);
          o[CT_OPEN + v] = to_cost(B(0, 1) + f);
        }
#undef B
      }
}

PD_INLINE int level_cost(const uint16_t *t, int v) {
  if (v <= CT_LEVELS) return t[v];
  v = v > LMAX ? LMAX : v;
  return t[CT_LEVELS - 6 + g_lidx[v]] + g_lextra[v];
}

/* No branch on whether a level is zero: that is a coin toss, and guessing it
 * wrong costs the CPU more than the sums do. */
PD_INLINE int tok_cost(const uint16_t (*ct)[3][CT_N], int ctx,
                       const int16_t *lev, int first, int last) {
  const uint16_t *t = ct[kBands[first]][ctx];
  if (last < first) return t[CT_END];
  int cost = 0;
  t += CT_OPEN;
  for (int n = first; n < last; n++) {
    int v = lev[n] < 0 ? -lev[n] : lev[n], c = v > 2 ? 2 : v;
    cost += level_cost(t, v);
    t = ct[kBands[n + 1]][c] + (v ? CT_OPEN : CT_RUN);
  }
  int v = lev[last] < 0 ? -lev[last] : lev[last];
  cost += level_cost(t, v);
  return last < 15 ? cost + ct[kBands[last + 1]][v > 1 ? 2 : 1][CT_END] : cost;
}

PD_INLINE void tput(tsink *s, const uint8_t *p, int k, int bit) {
  if (s->op == 0)
    s->cost += g_bitc[p[k]][bit];
  else if (s->op == 1)
    s->st[(p - s->pbase) + k][bit]++;
  else
    vbw_put(s->bw, p[k], bit);
}

PD_INLINE void tfix(tsink *s, int pr, int bit) {
  if (s->op == 0)
    s->cost += g_bitc[pr][bit];
  else if (s->op == 2)
    vbw_put(s->bw, pr, bit);
}

/* Mirror image of vp8_coeffs(). */
static void tok_block(tsink *s, int type, int ctx, const int16_t *lev,
                      int first, int last) {
  if (s->op == 0 && s->ct) {
    s->cost += COST_BIT *
               (float)tok_cost((*s->ct)[type], ctx, lev, first, last);
    return;
  }
  const uint8_t(*prob)[3][11] = s->prob[type];
  int n = first;
  const uint8_t *p = prob[kBands[n]][ctx];
  if (last < n) {
    tput(s, p, 0, 0);
    return;
  }
  for (;;) {
    tput(s, p, 0, 1);
    while (lev[n] == 0) {
      tput(s, p, 1, 0);
      n++;
      p = prob[kBands[n]][0];
    }
    tput(s, p, 1, 1);
    int v = lev[n] < 0 ? -lev[n] : lev[n];
    if (v == 1) {
      tput(s, p, 2, 0);
    } else {
      tput(s, p, 2, 1);
      if (v <= 4) {
        tput(s, p, 3, 0);
        if (v == 2) {
          tput(s, p, 4, 0);
        } else {
          tput(s, p, 4, 1);
          tput(s, p, 5, v == 4);
        }
      } else if (v <= 10) {
        tput(s, p, 3, 1);
        tput(s, p, 6, 0);
        if (v <= 6) {
          tput(s, p, 7, 0);
          tfix(s, 159, v == 6);
        } else {
          tput(s, p, 7, 1);
          tfix(s, 165, (v - 7) >> 1);
          tfix(s, 145, (v - 7) & 1);
        }
      } else {
        tput(s, p, 3, 1);
        tput(s, p, 6, 1);
        int cat = v < 19 ? 0 : v < 35 ? 1 : v < 67 ? 2 : 3;
        tput(s, p, 8, cat >> 1);
        tput(s, p, 9 + (cat >> 1), cat & 1);
        int ex = v - (3 + (8 << cat)), L = 0;
        const uint8_t *tb = kCat3456[cat];
        while (tb[L]) L++;
        for (int i = 0; i < L; i++) tfix(s, tb[i], (ex >> (L - 1 - i)) & 1);
      }
    }
    tfix(s, 128, lev[n] < 0);
    n++;
    if (n == 16) return;
    p = prob[kBands[n]][v == 1 ? 1 : 2];
    if (n > last) {
      tput(s, p, 0, 0);
      return;
    }
  }
}

/* Greedy rate-distortion pass over a quantized block: shrinks levels one
 * step at a time, from the tail, while distortion + lambda/2 * rate drops.
 * dsc maps squared coefficient error to pixel SSE. */
static int rd_requant(const int16_t *coef, int first, const vqm *Q, int t0,
                      int type, int ctx, float lam, float dsc, const tsink *ts0,
                      int16_t *lev, int16_t *deq, int last) {
  if (last < first) return last;
  const uint16_t(*ct)[3][CT_N] = (*ts0->ct)[type];
  /* before[n]: cost ahead of level n, coded with row[n].
   * ended[n]: cost of the block were n its last level. */
  int before[16], ended[16], prev[16], pn = -1, sum = 0;
  const uint16_t *row[16], *t = ct[kBands[first]][ctx] + CT_OPEN;
  const int none = ct[kBands[first]][ctx][CT_END];
  for (int n = first; n <= last; n++) {
    int v = lev[n] < 0 ? -lev[n] : lev[n], c = v > 2 ? 2 : v;
    before[n] = sum;
    row[n] = t;
    prev[n] = pn;
    sum += level_cost(t, v);
    const uint16_t(*next)[CT_N] = ct[kBands[n + 1]];
    ended[n] = n < 15 ? sum + next[c][CT_END] : sum;
    if (v) pn = n;
    t = next[c] + (v ? CT_OPEN : CT_RUN);
  }
  /* rest[c]: cost of what follows level n when that level has class c */
  int rest[3] = {0, 0, 0};
  if (last < 15)
    for (int c = 1; c < 3; c++) rest[c] = ct[kBands[last + 1]][c][CT_END];
  for (int n = last; n >= first; n--) {
    int l = lev[n] < 0 ? -lev[n] : lev[n];
    if (l) {
      int j = kZigzag[n], q = Q->q[t0][n > 0], c = coef[j];
      int nl = lev[n] < 0 ? lev[n] + 1 : lev[n] - 1, tail = n == last;
      float e0 = (float)(c - lev[n] * q), e1 = (float)(c - nl * q);
      float dd = (e1 * e1 - e0 * e0) * dsc;
      int cur = before[n] + level_cost(row[n], l) + rest[l > 2 ? 2 : l];
      int cost;
      if (l == 1 && tail)
        cost = prev[n] < 0 ? none : ended[prev[n]];
      else
        cost = before[n] + level_cost(row[n], l - 1) + rest[l > 3 ? 2 : l - 1];
      if (dd + 0.5f * lam * COST_BIT * (float)(cost - cur) < 0) {
        lev[n] = (int16_t)nl;
        deq[j] = (int16_t)(nl * q);
        l--;
        if (!l && tail) {
          last = prev[n];
          if (last < 0) return -1;
          for (int k = 1; k < 3; k++) rest[k] = ct[kBands[last + 1]][k][CT_END];
          n = last + 1;
          continue;
        }
      }
    }
    int after = rest[l > 2 ? 2 : l];
    const uint16_t(*here)[CT_N] = ct[kBands[n]];
    rest[0] = level_cost(here[0] + CT_RUN, l) + after;
    rest[1] = level_cost(here[1] + CT_OPEN, l) + after;
    rest[2] = level_cost(here[2] + CT_OPEN, l) + after;
  }
  return last;
}

typedef struct {
  uint8_t seg, is4, ymode, uvmode, skip, inner;
  uint8_t bm[16];
  int8_t last[25];
  int16_t lev[25][16];
} vmb;

/* Writes or measures the residual tokens of one macroblock, updating the
 * non-zero contexts exactly like the decoder. */
static void tok_mb(tsink *s, const vmb *mb, uint8_t *tnz, uint8_t *lnz) {
  int first = 0, type = 3;
  if (!mb->is4) {
    int f = mb->last[24] >= 0;
    tok_block(s, 1, tnz[8] + lnz[8], mb->lev[24], 0, mb->last[24]);
    tnz[8] = lnz[8] = (uint8_t)f;
    first = 1;
    type = 0;
  }
  for (int y = 0; y < 4; y++)
    for (int x = 0; x < 4; x++) {
      int b = y * 4 + x, f = mb->last[b] >= first;
      tok_block(s, type, tnz[x] + lnz[y], mb->lev[b], first, mb->last[b]);
      tnz[x] = lnz[y] = (uint8_t)f;
    }
  for (int ch = 0; ch < 2; ch++)
    for (int y = 0; y < 2; y++)
      for (int x = 0; x < 2; x++) {
        int b = 16 + ch * 4 + y * 2 + x, f = mb->last[b] >= 0;
        int ti = 4 + ch * 2 + x, li = 4 + ch * 2 + y;
        tok_block(s, 2, tnz[ti] + lnz[li], mb->lev[b], 0, mb->last[b]);
        tnz[ti] = lnz[li] = (uint8_t)f;
      }
}

typedef struct {
  int w, h, mbw, mbh, effort, nseg, threads;
  size_t ys, uvs;
  uint8_t *sy, *su, *sv;
  uint8_t *ry, *ru, *rv;
  vqm q[4];
  vmb *mb;
  uint8_t prob[4][8][3][11];
  vctab ct;
  uint8_t *tnz, *it;
  int *prog;
  int i4modes, rdq;
  int py0, py1; /* macroblock rows covered by the current pass */
  int flv[4];
} venc;

/* w is 4, 8 or 16 */
PD_INLINE int sse_blk(const uint8_t *a, size_t as, const uint8_t *b, int bs,
                      int w, int h) {
  if (w == 4) {
    v4i s = {0};
    for (int y = 0; y < h; y++) {
      v4i d = ld4(a + y * as) - ld4(b + y * bs);
      s += d * d;
    }
    return s[0] + s[1] + s[2] + s[3];
  }
  v8i s = {0};
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x += 8) {
      v8b p, q;
      memcpy(&p, a + y * as + x, 8);
      memcpy(&q, b + y * bs + x, 8);
      v8s d = __builtin_convertvector(p, v8s) - __builtin_convertvector(q, v8s);
      v8i e = __builtin_convertvector(d, v8i);
      s += e * e;
    }
  int t = 0;
  for (int k = 0; k < 8; k++) t += s[k];
  return t;
}

PD_INLINE float ymode_bits(int m) {
  switch (m) {
    case M_DC: return g_bitc[156][0] + g_bitc[163][0];
    case M_VE: return g_bitc[156][0] + g_bitc[163][1];
    case M_HE: return g_bitc[156][1] + g_bitc[128][0];
    default: return g_bitc[156][1] + g_bitc[128][1];
  }
}

PD_INLINE float uvmode_bits(int m) {
  switch (m) {
    case M_DC: return g_bitc[142][0];
    case M_VE: return g_bitc[142][1] + g_bitc[114][0];
    case M_TM: return g_bitc[142][1] + g_bitc[114][1] + g_bitc[183][1];
    default: return g_bitc[142][1] + g_bitc[114][1] + g_bitc[183][0];
  }
}

static float bmode_sum(int top, int left, int m) {
  const uint8_t *pr = kf_bmode_probs + (top * 10 + left) * 9;
  float c = 0;
  for (int i = 0; i < g_bm_len[m]; i++)
    c += g_bitc[pr[g_bm_node[m][i] >> 1]][g_bm_bit[m][i]];
  return c;
}

static float g_bmbits[10][10][10];

static void init_bmode_bits(void) {
  for (int t = 0; t < 10; t++)
    for (int l = 0; l < 10; l++)
      for (int m = 0; m < 10; m++) g_bmbits[t][l][m] = bmode_sum(t, l, m);
}

static const uint8_t kI4Order[10] = {M_DC, M_TM, M_VE, M_HE, M_LD,
                                     M_RD, M_VR, M_VL, M_HD, M_HU};

/* Codes the 16x16 prediction in p0 in place and returns its RD cost, or
 * NO_LIMIT as soon as the rate alone reaches best. */
static float i16_eval(const vqm *Q, const tsink *ts0, const uint8_t *sY,
                      size_t ys, uint8_t *p0, const uint8_t *tnz,
                      const uint8_t *lnz, int m, int rdq, float best,
                      int16_t (*lev)[16], int8_t *last) {
  tsink ts = *ts0;
  int16_t coef[256], dc[16], y2[16], deq2[16], rec[256];
  for (int b = 0; b < 16; b++) {
    int bx = (b & 3) * 4, by = (b >> 2) * 4;
    fdct4(sY + by * ys + bx, (int)ys, p0 + by * BPS + bx, coef + b * 16);
    dc[b] = coef[b * 16];
  }
  fwht4(dc, y2);
  int l2 = quant_blk(y2, 0, Q, 1, lev[24], deq2);
  if (rdq)
    l2 = rd_requant(y2, 0, Q, 1, 1, tnz[8] + lnz[8], Q->lam16, 1.f / 16,
                    &ts, lev[24], deq2, l2);
  last[24] = (int8_t)l2;
  memset(rec, 0, sizeof(rec));
  iwht(deq2, rec);
  uint8_t tz[9], lz[9];
  memcpy(tz, tnz, 9);
  memcpy(lz, lnz, 9);
  for (int y = 0; y < 4; y++)
    for (int x = 0; x < 4; x++) {
      int b = y * 4 + x;
      int16_t dq[16];
      int l = quant_blk(coef + b * 16, 1, Q, 0, lev[b], dq);
      if (rdq)
        l = rd_requant(coef + b * 16, 1, Q, 0, 0, tz[x] + lz[y], Q->lam16,
                       0.25f, &ts, lev[b], dq, l);
      last[b] = (int8_t)l;
      tz[x] = lz[y] = l >= 1;
      dq[0] = rec[b * 16];
      memcpy(rec + b * 16, dq, sizeof(dq));
    }
  memcpy(tz, tnz, 9);
  memcpy(lz, lnz, 9);
  ts.op = 0;
  ts.cost = ymode_bits(m) + g_bitc[145][1];
  tok_block(&ts, 1, tz[8] + lz[8], lev[24], 0, last[24]);
  for (int y = 0; y < 4; y++)
    for (int x = 0; x < 4; x++) {
      int b = y * 4 + x;
      tok_block(&ts, 0, tz[x] + lz[y], lev[b], 1, last[b]);
      tz[x] = lz[y] = last[b] >= 1;
      if (Q->lam16 * ts.cost >= best) return NO_LIMIT;
    }
  for (int b = 0; b < 16; b++) {
    uint64_t any[4];
    memcpy(any, rec + b * 16, 32);
    uint8_t *p = p0 + (b >> 2) * 4 * BPS + (b & 3) * 4;
    if (any[0] | any[1] | any[2] | any[3]) idct_enc(rec + b * 16, p, p);
  }
  float d = (float)sse_blk(sY, ys, p0, BPS, 16, 16);
  return d + Q->lam16 * ts.cost;
}

static float uv_eval(const vqm *Q, const tsink *ts0, const uint8_t *sU,
                     const uint8_t *sV, size_t uvs, uint8_t *pu, uint8_t *pv,
                     const uint8_t *tnz, const uint8_t *lnz, int m, int rdq,
                     float best, int16_t (*lev)[16], int8_t *last) {
  tsink ts = *ts0;
  int16_t rec[8][16];
  uint8_t tz[9], lz[9];
  memcpy(tz, tnz, 9);
  memcpy(lz, lnz, 9);
  ts.op = 0;
  float rate = uvmode_bits(m);
  for (int ch = 0; ch < 2; ch++)
    for (int y = 0; y < 2; y++)
      for (int x = 0; x < 2; x++) {
        int b = ch * 4 + y * 2 + x;
        uint8_t *p = ch ? pv : pu;
        const uint8_t *sp = ch ? sV : sU;
        int ti = 4 + ch * 2 + x, li = 4 + ch * 2 + y;
        int16_t coef[16], *dq = rec[b];
        fdct4(sp + y * 4 * uvs + x * 4, (int)uvs, p + y * 4 * BPS + x * 4, coef);
        int l = quant_blk(coef, 0, Q, 2, lev[b], dq);
        if (rdq)
          l = rd_requant(coef, 0, Q, 2, 2, tz[ti] + lz[li], Q->lamuv, 0.25f,
                         &ts, lev[b], dq, l);
        last[b] = (int8_t)l;
        ts.cost = 0;
        tok_block(&ts, 2, tz[ti] + lz[li], lev[b], 0, l);
        rate += ts.cost;
        tz[ti] = lz[li] = l >= 0;
        if (Q->lamuv * rate >= best) return NO_LIMIT;
      }
  for (int b = 0; b < 8; b++) {
    uint8_t *p = (b & 4 ? pv : pu) + (b >> 1 & 1) * 4 * BPS + (b & 1) * 4;
    if (last[b] >= 0) idct_enc(rec[b], p, p);
  }
  float d = (float)(sse_blk(sU, uvs, pu, BPS, 8, 8) +
                    sse_blk(sV, uvs, pv, BPS, 8, 8));
  return d + Q->lamuv * rate;
}

/* Mode decision and reconstruction of one macroblock. */
static void enc_mb(venc *E, int mbx, int mby, uint8_t *lnz, uint8_t *il) {
  vmb *mb = &E->mb[(size_t)mby * E->mbw + mbx];
  const vqm *Q = &E->q[mb->seg];
  uint8_t *tnz = E->tnz + 9 * mbx, *it = E->it + 4 * mbx;
  const size_t ys = E->ys, uvs = E->uvs;
  const uint8_t *sY = E->sy + (size_t)mby * 16 * ys + (size_t)mbx * 16;
  const uint8_t *sU = E->su + (size_t)mby * 8 * uvs + (size_t)mbx * 8;
  const uint8_t *sV = E->sv + (size_t)mby * 8 * uvs + (size_t)mbx * 8;
  uint8_t *rY = E->ry + (size_t)mby * 16 * ys + (size_t)mbx * 16;
  uint8_t *rU = E->ru + (size_t)mby * 8 * uvs + (size_t)mbx * 8;
  uint8_t *rV = E->rv + (size_t)mby * 8 * uvs + (size_t)mbx * 8;
  uint8_t ybuf[17 * BPS], ubuf[9 * BPS], vbuf[9 * BPS];
  uint8_t *y0 = ybuf + BPS + 8, *u0 = ubuf + BPS + 8, *v0 = vbuf + BPS + 8;
  mb_borders(rY, rU, rV, ys, uvs, mbx, mby, E->mbw, y0, u0, v0);
  tsink ts;
  memset(&ts, 0, sizeof(ts));
  ts.prob = (const uint8_t(*)[8][3][11])E->prob;
  ts.pbase = &E->prob[0][0][0][0];
  ts.ct = &E->ct;

  /* Copying the winner costs 512 bytes a mode; swapping pointers is free. */
  uint8_t ytry[17 * BPS], ybest[17 * BPS];
  memcpy(ytry, ybuf, sizeof(ytry));
  memcpy(ybest, ybuf, sizeof(ybest));
  uint8_t *best16 = ybest + BPS + 8, *try16 = ytry + BPS + 8;
  int16_t levs[2][25][16], (*blev)[16] = levs[0], (*tlev)[16] = levs[1];
  int8_t lasts[2][25], *blast = lasts[0], *tlast = lasts[1];
  float j16 = NO_LIMIT;
  int m16 = M_DC;
  for (int m = 0; m < 4 + E->rdq; m++) {
    int mm = m < 4 ? m : m16;
    pred_big(try16, 16, mm, mby > 0, mbx > 0);
    float jj = i16_eval(Q, &ts, sY, ys, try16, tnz, lnz, mm, m == 4,
                        m == 4 ? NO_LIMIT : j16, tlev, tlast);
    if (jj < j16 || m == 4) {
      j16 = jj;
      m16 = mm;
      uint8_t *p = best16;
      best16 = try16;
      try16 = p;
      int16_t(*l)[16] = blev;
      blev = tlev;
      tlev = l;
      int8_t *e = blast;
      blast = tlast;
      tlast = e;
    }
  }

  int is4 = 0;
  uint8_t bm[16];
  int16_t lev4[16][16];
  int8_t last4[16];
  uint8_t wb4[17 * BPS];
  int i4rd = E->rdq && E->effort >= 8;
  if (E->i4modes > 0) {
    memcpy(wb4, ybuf, sizeof(wb4));
    uint8_t *q0 = wb4 + BPS + 8;
    uint8_t *tr = q0 - BPS + 16;
    for (int k = 1; k < 4; k++) memcpy(tr + k * 4 * BPS, tr, 4);
    uint8_t tz[4], lz[4], tm[4], lm[4];
    memcpy(tz, tnz, 4);
    memcpy(lz, lnz, 4);
    memcpy(tm, it, 4);
    memcpy(lm, il, 4);
    float j4 = Q->lam4 * g_bitc[145][0];
    for (int n = 0; n < 16 && j4 < j16; n++) {
      int bx = n & 3, by = n >> 2;
      uint8_t *dst = q0 + by * 4 * BPS + bx * 4;
      const uint8_t *src = sY + by * 4 * ys + bx * 4;
      float bj = 3e38f;
      int bmode = M_DC;
      uint8_t brec[4 * BPS], bpred[4 * BPS];
      int16_t bcoef[16], bdq[16];
      const float *bits = g_bmbits[tm[bx]][lm[by]];
      const int ctx = tz[bx] + lz[by];
      const uint16_t(*ct)[3][CT_N] = E->ct[3];
      for (int mi = 0; mi < E->i4modes; mi++) {
        int m = kI4Order[mi];
        if (Q->lam4 * bits[m] >= bj) continue;
        pred4(dst, m);
        int16_t coef[16], lev[16], dq[16];
        fdct4(src, (int)ys, dst, coef);
        int last = quant_blk(coef, 0, Q, 0, lev, dq);
        if (i4rd)
          last = rd_requant(coef, 0, Q, 0, 3, ctx, Q->lam4, 0.25f, &ts, lev, dq,
                            last);
        uint8_t rec[4 * BPS];
        if (last >= 0)
          idct_enc(dq, dst, rec);
        else
          for (int y = 0; y < 4; y++) memcpy(rec + y * BPS, dst + y * BPS, 4);
        float d = (float)sse_blk(src, ys, rec, BPS, 4, 4);
        if (d + Q->lam4 * bits[m] >= bj) continue;
        float rate =
            bits[m] + COST_BIT * (float)tok_cost(ct, ctx, lev, 0, last);
        float jj = d + Q->lam4 * rate;
        if (jj < bj) {
          bj = jj;
          bmode = m;
          for (int y = 0; y < 4; y++) {
            memcpy(brec + y * BPS, rec + y * BPS, 4);
            memcpy(bpred + y * BPS, dst + y * BPS, 4);
          }
          memcpy(lev4[n], lev, sizeof(lev));
          memcpy(bcoef, coef, sizeof(coef));
          memcpy(bdq, dq, sizeof(dq));
          last4[n] = (int8_t)last;
        }
      }
      if (E->rdq && !i4rd && last4[n] >= 0) {
        int last = rd_requant(bcoef, 0, Q, 0, 3, ctx, Q->lam4, 0.25f, &ts,
                              lev4[n], bdq, last4[n]);
        last4[n] = (int8_t)last;
        if (last >= 0)
          idct_enc(bdq, bpred, brec);
        else
          for (int y = 0; y < 4; y++)
            memcpy(brec + y * BPS, bpred + y * BPS, 4);
        float d = (float)sse_blk(src, ys, brec, BPS, 4, 4);
        float rate = bits[bmode] +
                     COST_BIT * (float)tok_cost(ct, ctx, lev4[n], 0, last);
        bj = d + Q->lam4 * rate;
      }
      for (int y = 0; y < 4; y++) memcpy(dst + y * BPS, brec + y * BPS, 4);
      j4 += bj;
      bm[n] = (uint8_t)bmode;
      tz[bx] = lz[by] = last4[n] >= 0;
      tm[bx] = lm[by] = (uint8_t)bmode;
    }
    if (j4 < j16) is4 = 1;
  }

  float juv = 3e38f;
  int muv = M_DC;
  uint8_t uv[2][2][9 * BPS];
  for (int k = 0; k < 2; k++) {
    memcpy(uv[k][0], ubuf, sizeof(ubuf));
    memcpy(uv[k][1], vbuf, sizeof(vbuf));
  }
  uint8_t(*buv)[9 * BPS] = uv[0], (*tuv)[9 * BPS] = uv[1];
  int16_t uvlev[8][16];
  int8_t uvlast[8];
  for (int m = 0; m < 4 + E->rdq; m++) {
    int mm = m < 4 ? m : muv;
    uint8_t *pu = tuv[0] + BPS + 8, *pv = tuv[1] + BPS + 8;
    pred_big(pu, 8, mm, mby > 0, mbx > 0);
    pred_big(pv, 8, mm, mby > 0, mbx > 0);
    int16_t lev[8][16];
    int8_t last[8];
    float jj = uv_eval(Q, &ts, sU, sV, uvs, pu, pv, tnz, lnz, mm, m == 4,
                       m == 4 ? NO_LIMIT : juv, lev, last);
    if (jj < juv || m == 4) {
      juv = jj;
      muv = mm;
      uint8_t(*p)[9 * BPS] = buv;
      buv = tuv;
      tuv = p;
      memcpy(uvlev, lev, sizeof(lev));
      memcpy(uvlast, last, sizeof(last));
    }
  }

  mb->is4 = (uint8_t)is4;
  mb->uvmode = (uint8_t)muv;
  int inner = is4, any = 0;
  if (is4) {
    const uint8_t *q0 = wb4 + BPS + 8;
    for (int y = 0; y < 16; y++) memcpy(rY + y * ys, q0 + y * BPS, 16);
    memcpy(mb->bm, bm, 16);
    for (int b = 0; b < 16; b++) {
      memcpy(mb->lev[b], lev4[b], sizeof(lev4[b]));
      mb->last[b] = last4[b];
      any |= last4[b] >= 0;
    }
    mb->last[24] = -1;
    memset(mb->lev[24], 0, sizeof(mb->lev[24]));
    memcpy(it, bm + 12, 4);
    for (int y = 0; y < 4; y++) il[y] = bm[y * 4 + 3];
  } else {
    mb->ymode = (uint8_t)m16;
    for (int y = 0; y < 16; y++) memcpy(rY + y * ys, best16 + y * BPS, 16);
    for (int b = 0; b < 16; b++) {
      memcpy(mb->lev[b], blev[b], sizeof(blev[b]));
      mb->last[b] = blast[b];
      any |= blast[b] >= 1;
    }
    memcpy(mb->lev[24], blev[24], sizeof(blev[24]));
    mb->last[24] = blast[24];
    any |= blast[24] >= 0;
    memset(it, m16, 4);
    memset(il, m16, 4);
    if (blast[24] >= 0) {
      int16_t d2[16], rec[256];
      memset(d2, 0, sizeof(d2));
      for (int n = 0; n <= blast[24]; n++)
        d2[kZigzag[n]] = (int16_t)(blev[24][n] * Q->q[1][n > 0]);
      memset(rec, 0, sizeof(rec));
      iwht(d2, rec);
      for (int b = 0; b < 16; b++) inner |= rec[b * 16] != 0 || blast[b] >= 1;
    } else {
      for (int b = 0; b < 16; b++) inner |= blast[b] >= 1;
    }
  }
  for (int y = 0; y < 8; y++) {
    memcpy(rU + y * uvs, buv[0] + BPS + 8 + y * BPS, 8);
    memcpy(rV + y * uvs, buv[1] + BPS + 8 + y * BPS, 8);
  }
  for (int b = 0; b < 8; b++) {
    memcpy(mb->lev[16 + b], uvlev[b], sizeof(uvlev[b]));
    mb->last[16 + b] = uvlast[b];
    any |= uvlast[b] >= 0;
    inner |= uvlast[b] >= 0;
  }
  mb->skip = (uint8_t)!any;
  mb->inner = (uint8_t)inner;
  {
    tsink cs = ts;
    cs.op = 0;
    if (mb->skip) {
      memset(tnz, 0, 8);
      memset(lnz, 0, 8);
      if (!is4) tnz[8] = lnz[8] = 0;
    } else {
      tok_mb(&cs, mb, tnz, lnz);
    }
  }
}

typedef struct {
  venc *E;
  pthread_mutex_t mu;
  pthread_cond_t moved;
  int waiting;
} vrow_ctx;

/* Spinning is right for a moment only: on a busy machine the row above may
 * not be running at all, and the spin is what keeps it off the CPU. */
#define ROW_SPINS 200
/* A sleeper asks for a lead, or it would sleep again after each block. */
#define ROW_LEAD 8
/* Rows trail each other, so a narrow picture has no work for many threads. */
#define BLOCKS_PER_THREAD 12

static void row_wait(vrow_ctx *c, const int *prog, int need, int mbw) {
  for (int i = 0; i < ROW_SPINS; i++)
    if (__atomic_load_n(prog, __ATOMIC_ACQUIRE) >= need) return;
  need = need + ROW_LEAD < mbw ? need + ROW_LEAD : mbw;
  pthread_mutex_lock(&c->mu);
  __atomic_add_fetch(&c->waiting, 1, __ATOMIC_SEQ_CST);
  while (__atomic_load_n(prog, __ATOMIC_SEQ_CST) < need)
    pthread_cond_wait(&c->moved, &c->mu);
  __atomic_sub_fetch(&c->waiting, 1, __ATOMIC_SEQ_CST);
  pthread_mutex_unlock(&c->mu);
}

static void row_moved(vrow_ctx *c, int *prog, int done) {
  __atomic_store_n(prog, done, __ATOMIC_SEQ_CST);
  if (!__atomic_load_n(&c->waiting, __ATOMIC_SEQ_CST)) return;
  pthread_mutex_lock(&c->mu);
  pthread_cond_broadcast(&c->moved);
  pthread_mutex_unlock(&c->mu);
}

static void enc_row(void *ctx, int row) {
  vrow_ctx *c = (vrow_ctx *)ctx;
  venc *E = c->E;
  uint8_t lnz[9], il[4];
  memset(lnz, 0, sizeof(lnz));
  memset(il, M_DC, sizeof(il));
  row += E->py0;
  for (int x = 0; x < E->mbw; x++) {
    if (row > E->py0) {
      int need = x + 2 < E->mbw ? x + 2 : E->mbw;
      row_wait(c, &E->prog[row - 1], need, E->mbw);
    }
    enc_mb(E, x, row, lnz, il);
    row_moved(c, &E->prog[row], x + 1);
  }
}

static void venc_pass(venc *E) {
  venc_costs((const uint8_t(*)[8][3][11])E->prob, &E->ct);
  memset(E->tnz, 0, (size_t)E->mbw * 9);
  memset(E->it, M_DC, (size_t)E->mbw * 4);
  for (int r = 0; r < E->mbh; r++) E->prog[r] = 0;
  vrow_ctx c = {.E = E,
                .mu = PTHREAD_MUTEX_INITIALIZER,
                .moved = PTHREAD_COND_INITIALIZER};
  int threads = E->threads > 0 ? E->threads : pd_cpu_count();
  int room = E->mbw / BLOCKS_PER_THREAD + 1;
  pd_parallel_for(E->py1 - E->py0, threads < room ? threads : room, enc_row, &c);
  pthread_cond_destroy(&c.moved);
  pthread_mutex_destroy(&c.mu);
}

/* Counts token decisions of the whole frame under the current contexts. */
static void venc_stats(venc *E, uint32_t (*st)[2]) {
  memset(st, 0, sizeof(uint32_t) * 2 * 1056);
  memset(E->tnz, 0, (size_t)E->mbw * 9);
  tsink ts;
  memset(&ts, 0, sizeof(ts));
  ts.op = 1;
  ts.st = st;
  ts.pbase = &E->prob[0][0][0][0];
  ts.prob = (const uint8_t(*)[8][3][11])E->prob;
  for (int y = E->py0; y < E->py1; y++) {
    uint8_t lnz[9] = {0};
    for (int x = 0; x < E->mbw; x++) {
      const vmb *mb = &E->mb[(size_t)y * E->mbw + x];
      uint8_t *tnz = E->tnz + 9 * x;
      if (mb->skip) {
        memset(tnz, 0, 8);
        memset(lnz, 0, 8);
        if (!mb->is4) tnz[8] = lnz[8] = 0;
      } else {
        tok_mb(&ts, mb, tnz, lnz);
      }
    }
  }
}

/* Picks per-node probabilities that minimise tokens plus update cost. */
static void venc_probs(venc *E, uint32_t (*st)[2], uint8_t *upd) {
  uint8_t *pr = &E->prob[0][0][0][0];
  for (int i = 0; i < 1056; i++) {
    uint32_t n0 = st[i][0], n1 = st[i][1], tot = n0 + n1;
    int def = default_coeff_probs[i];
    upd[i] = 0;
    pr[i] = (uint8_t)def;
    if (!tot) continue;
    int np = (int)((n0 * 256ull + tot / 2) / tot);
    np = np < 1 ? 1 : np > 255 ? 255 : np;
    float c0 = (float)n0 * g_bitc[def][0] + (float)n1 * g_bitc[def][1];
    float c1 = (float)n0 * g_bitc[np][0] + (float)n1 * g_bitc[np][1];
    int up = coeff_update_probs[i];
    if (c1 + 8.f + g_bitc[up][1] < c0 + g_bitc[up][0]) {
      pr[i] = (uint8_t)np;
      upd[i] = 1;
    }
  }
}

/* Per-segment SSE of rows y0..y1 after loop filtering with levels lv. */
static void venc_filter_sse(const venc *E, const int *lv, int y0, int y1,
                            double *sse) {
  vp8d d;
  memset(&d, 0, sizeof(d));
  d.mbw = E->mbw;
  d.mbh = y1 - y0;
  d.ys = E->ys;
  d.uvs = E->uvs;
  size_t yn = d.ys * 16 * (size_t)d.mbh, un = d.uvs * 8 * (size_t)d.mbh;
  d.Y = (uint8_t *)malloc(yn);
  d.U = (uint8_t *)malloc(un);
  d.V = (uint8_t *)malloc(un);
  d.mbinfo = (uint8_t *)malloc((size_t)d.mbw * d.mbh);
  for (int s = 0; s < 4; s++) sse[s] = -1;
  if (d.Y && d.U && d.V && d.mbinfo) {
    memcpy(d.Y, E->ry + (size_t)y0 * 16 * d.ys, yn);
    memcpy(d.U, E->ru + (size_t)y0 * 8 * d.uvs, un);
    memcpy(d.V, E->rv + (size_t)y0 * 8 * d.uvs, un);
    for (int i = 0; i < d.mbw * d.mbh; i++) {
      const vmb *mb = &E->mb[(size_t)y0 * E->mbw + i];
      d.mbinfo[i] = (uint8_t)(mb->seg | mb->is4 << 2 | mb->inner << 3);
    }
    d.use_seg = 1;
    d.abs_delta = 1;
    for (int s = 0; s < 4; s++) {
      d.seg_lf[s] = lv[s];
      if (lv[s] > d.level) d.level = lv[s];
      sse[s] = 0;
    }
    d.ftype = d.level ? 2 : 0;
    vp8_fstrengths(&d);
    if (d.ftype) vp8_filter(&d);
    for (int my = 0; my < d.mbh; my++)
      for (int mx = 0; mx < d.mbw; mx++) {
        int sg = d.mbinfo[my * d.mbw + mx] & 3;
        size_t o = (size_t)my * 16 * d.ys + (size_t)mx * 16;
        const uint8_t *sy = E->sy + (size_t)y0 * 16 * d.ys + o;
        int t = sse_blk(sy, d.ys, d.Y + o, (int)d.ys, 16, 16);
        o = (size_t)my * 8 * d.uvs + (size_t)mx * 8;
        size_t so = (size_t)y0 * 8 * d.uvs + o;
        t += sse_blk(E->su + so, d.uvs, d.U + o, (int)d.uvs, 8, 8);
        t += sse_blk(E->sv + so, d.uvs, d.V + o, (int)d.uvs, 8, 8);
        sse[sg] += t;
      }
  }
  free(d.Y);
  free(d.U);
  free(d.V);
  free(d.mbinfo);
}

typedef struct {
  const venc *E;
  int (*lv)[4];
  double (*sse)[4];
  int y0, y1;
} vfjob;

static void vf_run(void *ctx, int i) {
  vfjob *j = (vfjob *)ctx;
  venc_filter_sse(j->E, j->lv[i], j->y0, j->y1, j->sse[i]);
}

/* Picks each segment's filter level by the SSE of its own macroblocks. */
static int venc_pick_filter(venc *E) {
  int lv[16][4], nl = 0;
  double sse[16][4];
  int step = E->effort >= 7 ? 4 : 8;
  int y0 = 0, y1 = E->mbh;
  size_t cap = E->effort >= 8 ? 8192 : 1024;
  if ((size_t)E->mbw * E->mbh > cap) {
    int band = (int)(cap / E->mbw);
    if (band < 4) band = 4;
    if (band > E->mbh) band = E->mbh;
    y0 = (E->mbh - band) / 2;
    y1 = y0 + band;
  }
  for (int l = 0; l <= 63 && nl < 16; l += step, nl++)
    for (int s = 0; s < 4; s++) lv[nl][s] = l;
  vfjob j = {E, lv, sse, y0, y1};
  pd_parallel_for(nl, E->threads, vf_run, &j);
  int best[4], seen[4] = {0}, all = 0;
  double bs[4];
  for (int i = y0 * E->mbw; i < y1 * E->mbw; i++) seen[E->mb[i].seg] = 1;
  for (int i = 1; i < nl; i++)
    if (sse[i][0] + sse[i][1] + sse[i][2] + sse[i][3] <
        sse[all][0] + sse[all][1] + sse[all][2] + sse[all][3])
      all = i;
  for (int s = 0; s < 4; s++) {
    int b = all;
    for (int i = 0; i < nl && seen[s]; i++)
      if (sse[i][s] < sse[b][s]) b = i;
    bs[s] = sse[b][s];
    best[s] = lv[b][s];
  }
  if (E->effort >= 5) {
    int fs = E->effort >= 8 ? 2 : 4, inc = step >= 8 ? fs : 1;
    nl = 0;
    for (int dl = -step + 1; dl <= step - 1 && nl < 16; dl += inc) {
      if (!dl) continue;
      for (int s = 0; s < 4; s++) {
        int l = best[s] + dl;
        lv[nl][s] = l < 0 ? 0 : l > 63 ? 63 : l;
      }
      nl++;
    }
    pd_parallel_for(nl, E->threads, vf_run, &j);
    for (int s = 0; s < 4; s++) {
      int b = best[s];
      for (int i = 0; i < nl && seen[s]; i++)
        if (sse[i][s] < bs[s]) {
          bs[s] = sse[i][s];
          b = lv[i][s];
        }
      best[s] = b;
    }
  }
  int lvl = 0;
  for (int s = 0; s < 4; s++) {
    E->flv[s] = s < E->nseg ? best[s] : best[0];
    if (E->flv[s] > lvl) lvl = E->flv[s];
  }
  return lvl;
}

/* Finer chroma steps than luma: RGB error is sensitive to chroma. */
#define UV_DQ_DC (-6)
#define UV_DQ_AC (-3)

static void venc_setq(vqm *Q, int qi) {
  qi = qi < 0 ? 0 : qi > 127 ? 127 : qi;
  Q->qi = qi;
  Q->q[0][0] = dc_q[qi];
  Q->q[0][1] = ac_q[qi];
  Q->q[1][0] = dc_q[qi] * 2;
  Q->q[1][1] = (ac_q[qi] * 101581) >> 16;
  if (Q->q[1][1] < 8) Q->q[1][1] = 8;
  Q->q[2][0] = dc_q[qclip(qi + UV_DQ_DC, 117)];
  Q->q[2][1] = ac_q[qclip(qi + UV_DQ_AC, 127)];
  /* rounding offsets in 1/256 of the step */
  const int kb[2] = {110, 120};
  for (int t = 0; t < 3; t++)
    for (int k = 0; k < 2; k++) {
      Q->iq[t][k] = (1 << 16) / Q->q[t][k];
      Q->bias[t][k] = (Q->q[t][k] * kb[k]) >> 8;
    }
  for (int t = 0; t < 3; t++)
    for (int j = 0; j < 16; j++) {
      Q->vbias[t][j] = (uint16_t)Q->bias[t][j > 0];
      Q->viq[t][j] = (uint32_t)Q->iq[t][j > 0];
      Q->vq[t][j] = (int16_t)Q->q[t][j > 0];
    }
  float qa = (float)Q->q[0][1];
  Q->lam16 = Q->lam4 = 0.02f * qa * qa;
  Q->lamuv = 0.01f * (float)(Q->q[2][1] * Q->q[2][1]);
}

/* Spatial-activity segmentation: smooth areas get finer quantizers. */
static void venc_segments(venc *E, int quality) {
  const int n = E->mbw * E->mbh;
  float *act = (float *)malloc(sizeof(float) * (size_t)n);
  double Qf = quality / 100.0;
  double lin = Qf < 0.75 ? Qf * (2.0 / 3.0) : 2.0 * Qf - 1.0;
  double cbase = pd_pow(lin, 1.0 / 3.0);
  int nseg = E->nseg;
  if (!act) nseg = 1;
  float ctr[4] = {0, 0, 0, 0};
  if (nseg > 1) {
    float mn = 1e30f, mx = -1e30f;
    for (int i = 0; i < n; i++) {
      int mx0 = i % E->mbw, my0 = i / E->mbw;
      const uint8_t *p = E->sy + (size_t)my0 * 16 * E->ys + (size_t)mx0 * 16;
      int s = 0;
      for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) {
          int c = p[y * E->ys + x];
          if (x < 15) s += abs(c - p[y * E->ys + x + 1]);
          if (y < 15) s += abs(c - p[(y + 1) * E->ys + x]);
        }
      act[i] = (float)pd_log2(1.0 + s / 480.0);
      if (act[i] < mn) mn = act[i];
      if (act[i] > mx) mx = act[i];
    }
    if (mx - mn < 0.05f) nseg = 1;
    for (int k = 0; k < nseg; k++) ctr[k] = mn + (mx - mn) * (k + 0.5f) / nseg;
    for (int it = 0; it < 8 && nseg > 1; it++) {
      double sum[4] = {0}, cnt[4] = {0};
      for (int i = 0; i < n; i++) {
        int b = 0;
        for (int k = 1; k < nseg; k++)
          if (fabsf(act[i] - ctr[k]) < fabsf(act[i] - ctr[b])) b = k;
        E->mb[i].seg = (uint8_t)b;
        sum[b] += act[i];
        cnt[b]++;
      }
      for (int k = 0; k < nseg; k++)
        if (cnt[k] > 0) ctr[k] = (float)(sum[k] / cnt[k]);
    }
    if (nseg > 1) {
      for (int i = 0; i < n; i++) {
        int b = 0;
        for (int k = 1; k < nseg; k++)
          if (fabsf(act[i] - ctr[k]) < fabsf(act[i] - ctr[b])) b = k;
        E->mb[i].seg = (uint8_t)b;
      }
    }
  }
  if (nseg <= 1)
    for (int i = 0; i < n; i++) E->mb[i].seg = 0;
  E->nseg = nseg;
  float lo = ctr[0], hi = ctr[nseg - 1];
  double mean = 0;
  for (int i = 0; i < n && nseg > 1; i++) mean += act[i];
  mean /= n;
  for (int k = 0; k < nseg; k++) {
    double alpha = 0;
    /* typical blocks keep the base q: alpha is centred on the mean */
    if (nseg > 1 && hi > lo)
      alpha = -255.0 * (ctr[k] - mean) / (hi - lo);
    alpha = alpha < -127 ? -127 : alpha > 127 ? 127 : alpha;
    double expn = 1.0 - 0.9 * 0.5 / 128.0 * alpha;
    double c = pd_pow(cbase, expn);
    venc_setq(&E->q[k], (int)(127.0 * (1.0 - c)));
  }
  free(act);
}

static void put_mb_modes(vbw *bw, const venc *E, const vmb *mb, int use_seg,
                         const uint8_t *segp, int skip_p, uint8_t *it,
                         uint8_t *il) {
  if (use_seg) {
    vbw_put(bw, segp[0], mb->seg >= 2);
    if (mb->seg < 2)
      vbw_put(bw, segp[1], mb->seg & 1);
    else
      vbw_put(bw, segp[2], mb->seg & 1);
  }
  vbw_put(bw, skip_p, mb->skip);
  vbw_put(bw, 145, !mb->is4);
  if (!mb->is4) {
    int m = mb->ymode;
    if (m == M_DC || m == M_VE) {
      vbw_put(bw, 156, 0);
      vbw_put(bw, 163, m == M_VE);
    } else {
      vbw_put(bw, 156, 1);
      vbw_put(bw, 128, m == M_TM);
    }
    memset(it, m, 4);
    memset(il, m, 4);
  } else {
    for (int y = 0; y < 4; y++) {
      int l = il[y];
      for (int x = 0; x < 4; x++) {
        int m = mb->bm[y * 4 + x];
        const uint8_t *pr = kf_bmode_probs + (it[x] * 10 + l) * 9;
        for (int i = 0; i < g_bm_len[m]; i++)
          vbw_put(bw, pr[g_bm_node[m][i] >> 1], g_bm_bit[m][i]);
        it[x] = (uint8_t)m;
        l = m;
      }
      il[y] = (uint8_t)l;
    }
  }
  int u = mb->uvmode;
  vbw_put(bw, 142, u != M_DC);
  if (u != M_DC) {
    vbw_put(bw, 114, u != M_VE);
    if (u != M_VE) vbw_put(bw, 183, u == M_TM);
  }
  (void)E;
}

PD_INLINE int prob8(uint64_t a, uint64_t tot) {
  if (!tot) return 255;
  int p = (int)((a * 256 + tot / 2) / tot);
  return p < 1 ? 1 : p > 255 ? 255 : p;
}

static int venc_write(venc *E, const uint8_t *upd, int level, pd_buf *out) {
  pd_buf p0 = {0}, p1 = {0};
  vbw bw, tw;
  vbw_init(&bw, &p0);
  vbw_init(&tw, &p1);
  const int n = E->mbw * E->mbh, use_seg = E->nseg > 1;
  uint64_t sc[4] = {0}, nskip = 0;
  for (int i = 0; i < n; i++) {
    sc[E->mb[i].seg]++;
    nskip += E->mb[i].skip;
  }
  uint8_t segp[3] = {(uint8_t)prob8(sc[0] + sc[1], (uint64_t)n),
                     (uint8_t)prob8(sc[0], sc[0] + sc[1]),
                     (uint8_t)prob8(sc[2], sc[2] + sc[3])};
  int skip_p = prob8((uint64_t)n - nskip, (uint64_t)n);
  vbw_put(&bw, 128, 0);
  vbw_put(&bw, 128, 0);
  vbw_lit(&bw, (uint32_t)use_seg, 1);
  if (use_seg) {
    vbw_lit(&bw, 1, 1);
    vbw_lit(&bw, 1, 1);
    vbw_lit(&bw, 1, 1);
    for (int s = 0; s < 4; s++) {
      vbw_lit(&bw, 1, 1);
      vbw_signed(&bw, E->q[s < E->nseg ? s : 0].qi, 7);
    }
    for (int s = 0; s < 4; s++) {
      vbw_lit(&bw, 1, 1);
      vbw_signed(&bw, E->flv[s], 6);
    }
    for (int s = 0; s < 3; s++) {
      vbw_lit(&bw, 1, 1);
      vbw_lit(&bw, segp[s], 8);
    }
  }
  vbw_lit(&bw, 0, 1);
  vbw_lit(&bw, (uint32_t)level, 6);
  vbw_lit(&bw, 0, 3);
  vbw_lit(&bw, 0, 1);
  vbw_lit(&bw, 0, 2);
  vbw_lit(&bw, (uint32_t)E->q[0].qi, 7);
  vbw_lit(&bw, 0, 1);
  vbw_lit(&bw, 0, 1);
  vbw_lit(&bw, 0, 1);
  vbw_lit(&bw, 1, 1);
  vbw_signed(&bw, UV_DQ_DC, 4);
  vbw_lit(&bw, 1, 1);
  vbw_signed(&bw, UV_DQ_AC, 4);
  vbw_lit(&bw, 0, 1);
  const uint8_t *pr = &E->prob[0][0][0][0];
  for (int i = 0; i < 1056; i++) {
    vbw_put(&bw, coeff_update_probs[i], upd[i]);
    if (upd[i]) vbw_lit(&bw, pr[i], 8);
  }
  vbw_lit(&bw, 1, 1);
  vbw_lit(&bw, (uint32_t)skip_p, 8);
  tsink ts;
  memset(&ts, 0, sizeof(ts));
  ts.op = 2;
  ts.bw = &tw;
  ts.pbase = pr;
  ts.prob = (const uint8_t(*)[8][3][11])E->prob;
  memset(E->tnz, 0, (size_t)E->mbw * 9);
  memset(E->it, M_DC, (size_t)E->mbw * 4);
  for (int y = 0; y < E->mbh; y++) {
    uint8_t lnz[9] = {0}, il[4];
    memset(il, M_DC, 4);
    for (int x = 0; x < E->mbw; x++) {
      const vmb *mb = &E->mb[(size_t)y * E->mbw + x];
      put_mb_modes(&bw, E, mb, use_seg, segp, skip_p, E->it + 4 * x, il);
      uint8_t *tnz = E->tnz + 9 * x;
      if (mb->skip) {
        memset(tnz, 0, 8);
        memset(lnz, 0, 8);
        if (!mb->is4) tnz[8] = lnz[8] = 0;
      } else {
        tok_mb(&ts, mb, tnz, lnz);
      }
    }
  }
  vbw_flush(&bw);
  vbw_flush(&tw);
  int err = bw.err || tw.err ? PD_ERR_NOMEM : PD_OK;
  if (!err && p0.n >= (1u << 19)) err = PD_ERR_LIMIT;
  if (!err) {
    uint32_t tag = (uint32_t)p0.n << 5 | 1u << 4;
    uint8_t hdr[10] = {(uint8_t)tag, (uint8_t)(tag >> 8), (uint8_t)(tag >> 16),
                       0x9d, 0x01, 0x2a, (uint8_t)E->w, (uint8_t)(E->w >> 8),
                       (uint8_t)E->h, (uint8_t)(E->h >> 8)};
    if (pd_buf_put(out, hdr, 10) || pd_buf_put(out, p0.p, p0.n) ||
        pd_buf_put(out, p1.p, p1.n))
      err = PD_ERR_NOMEM;
  }
  pd_buf_free(&p0);
  pd_buf_free(&p1);
  return err;
}

static void venc_free(venc *E) {
  free(E->sy);
  free(E->su);
  free(E->sv);
  free(E->ry);
  free(E->ru);
  free(E->rv);
  free(E->mb);
  free(E->tnz);
  free(E->it);
  free(E->prog);
}

PD_INLINE uint8_t clamp8i(int v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); }

typedef struct {
  const venc *E;
  const uint32_t *argb;
  const uint8_t *u0, *v0;
  int band;
} vsuv;

/* Plain loops the compiler can vectorize; gcc needs -O3 to do it. */
#if defined(__GNUC__) && !defined(__clang__)
#define PD_LOOPS __attribute__((optimize("O3")))
#else
#define PD_LOOPS
#endif

/* One chroma row upsampled exactly as ups_pair() does. */
PD_LOOPS static void ups_row(const uint8_t *restrict t, const uint8_t *restrict c,
                             uint8_t *restrict o, int w) {
  int last = (w - 1) >> 1;
  o[0] = (uint8_t)((3 * t[0] + c[0] + 2) >> 2);
  for (int x = 0; x < last; x++) {
    int a = t[x] + t[x + 1] + c[x] + c[x + 1] + 8;
    int d12 = (a + 2 * (t[x + 1] + c[x])) >> 3;
    int d03 = (a + 2 * (t[x] + c[x + 1])) >> 3;
    o[2 * x + 1] = (uint8_t)((d12 + t[x]) >> 1);
    o[2 * x + 2] = (uint8_t)((d03 + t[x + 1]) >> 1);
  }
  if (!(w & 1)) o[w - 1] = (uint8_t)((3 * t[last] + c[last] + 2) >> 2);
}

/* What the decoder will be off by, per pixel, for a row of the source. */
PD_LOOPS static void rgb_error(const uint32_t *restrict src,
                               const uint8_t *restrict y,
                               const uint8_t *restrict u,
                               const uint8_t *restrict v, int *restrict er,
                               int *restrict eg, int *restrict eb, int w) {
  for (int x = 0; x < w; x++) {
    int yy = (y[x] * 19077) >> 8;
    int r = (yy + ((v[x] * 26149) >> 8) - 14234) >> 6;
    int g = (yy - ((u[x] * 6419) >> 8) - ((v[x] * 13320) >> 8) + 8708) >> 6;
    int b = (yy + ((u[x] * 33050) >> 8) - 17685) >> 6;
    r = r < 0 ? 0 : r > 255 ? 255 : r;
    g = g < 0 ? 0 : g > 255 ? 255 : g;
    b = b < 0 ? 0 : b > 255 ? 255 : b;
    er[x] = (int)((src[x] >> 16) & 255) - r;
    eg[x] = (int)((src[x] >> 8) & 255) - g;
    eb[x] = (int)(src[x] & 255) - b;
  }
}

PD_LOOPS static void uv_error(const int *restrict er, const int *restrict eg,
                              const int *restrict eb, int *restrict eu,
                              int *restrict ev, int n) {
  for (int i = 0; i < n; i++) {
    int r = er[2 * i] + er[2 * i + 1], g = eg[2 * i] + eg[2 * i + 1];
    int b = eb[2 * i] + eb[2 * i + 1];
    eu[i] += 33050 * b - 6419 * g;
    ev[i] += 26149 * r - 13320 * g;
  }
}

/* Row r's error against the source, given both chroma planes. */
static void row_error(const vsuv *j, const uint8_t *U, const uint8_t *V, int r,
                      uint8_t *uv, int *e) {
  const venc *E = j->E;
  const int w = E->w, k = r >> 1;
  const size_t uvs = E->uvs, stride = (size_t)w + 1;
  int far = r & 1 ? (r + 1 < E->h ? k + 1 : k) : (k ? k - 1 : 0);
  ups_row(U + (size_t)k * uvs, U + (size_t)far * uvs, uv, w);
  ups_row(V + (size_t)k * uvs, V + (size_t)far * uvs, uv + stride, w);
  rgb_error(j->argb + (size_t)r * w, E->sy + (size_t)r * E->ys, uv, uv + stride,
            e, e + stride, e + 2 * stride, w);
}

/* Box chroma blurs under fancy upsampling; one Newton step on RGB error. */
static void sharp_uv_band(void *ctx, int bi) {
  const vsuv *j = (const vsuv *)ctx;
  const venc *E = j->E;
  const int w = E->w, h = E->h, cw = (w + 1) >> 1, ch = (h + 1) >> 1;
  const size_t uvs = E->uvs, stride = (size_t)w + 1;
  int k0 = bi * j->band, k1 = k0 + j->band < ch ? k0 + j->band : ch;
  uint8_t *uv = (uint8_t *)malloc(2 * stride);
  /* calloc: the spare column stays zero for odd widths */
  int *e = (int *)calloc(3 * stride + 2 * (size_t)cw, sizeof(int));
  for (int k = k0; k < k1 && uv && e; k++) {
    int *eu = e + 3 * stride, *ev = eu + cw;
    memset(eu, 0, sizeof(int) * 2 * (size_t)cw);
    for (int r = 2 * k; r <= 2 * k + 1 && r < h; r++) {
      row_error(j, j->u0, j->v0, r, uv, e);
      uv_error(e, e + stride, e + 2 * stride, eu, ev, cw);
    }
    const uint8_t *su = j->u0 + (size_t)k * uvs, *sv = j->v0 + (size_t)k * uvs;
    uint8_t *du = E->su + (size_t)k * uvs, *dv = E->sv + (size_t)k * uvs;
    /* Newton step: squared RGB gain of U or V times the 9/16 tap */
    for (int i = 0; i < cw; i++) {
      du[i] = clamp8i(su[i] + eu[i] / 4 / 38800);
      dv[i] = clamp8i(sv[i] + ev[i] / 4 / 29600);
    }
  }
  free(uv);
  free(e);
}

static void sharp_y_band(void *ctx, int bi) {
  const vsuv *j = (const vsuv *)ctx;
  const venc *E = j->E;
  const int w = E->w, h = E->h, ch = (h + 1) >> 1;
  const size_t stride = (size_t)w + 1;
  int k0 = bi * j->band, k1 = k0 + j->band < ch ? k0 + j->band : ch;
  uint8_t *uv = (uint8_t *)malloc(2 * stride);
  int *e = (int *)malloc(sizeof(int) * 3 * stride);
  for (int r = 2 * k0; r < 2 * k1 && r < h && uv && e; r++) {
    row_error(j, E->su, E->sv, r, uv, e);
    uint8_t *yy = E->sy + (size_t)r * E->ys;
    const int *eg = e + stride, *eb = eg + stride;
    /* gain 1.164 per channel; tuned a little below the Newton step */
    for (int x = 0; x < w; x++)
      yy[x] = clamp8i(yy[x] + (e[x] + eg[x] + eb[x]) * 19077 / 57000);
  }
  free(uv);
  free(e);
}

static void venc_sharp_yuv(venc *E, const uint32_t *argb) {
  size_t un = E->uvs * (size_t)E->mbh * 8;
  uint8_t *u0 = (uint8_t *)malloc(2 * un);
  if (!u0) return;
  memcpy(u0, E->su, un);
  memcpy(u0 + un, E->sv, un);
  vsuv j = {E, argb, u0, u0 + un, 16};
  int ch = (E->h + 1) >> 1;
  pd_parallel_for((ch + j.band - 1) / j.band, E->threads, sharp_uv_band, &j);
  pd_parallel_for((ch + j.band - 1) / j.band, E->threads, sharp_y_band, &j);
  free(u0);
}

PD_LOOPS static void luma_row(const uint32_t *restrict src,
                              uint8_t *restrict o, int w, int full) {
  for (int x = 0; x < w; x++) {
    int r = (src[x] >> 16) & 255, g = (src[x] >> 8) & 255, b = src[x] & 255;
    /* within 16..235, so nothing to clamp */
    o[x] = (uint8_t)((16839 * r + 33059 * g + 6420 * b + (16 << 16) + 32768) >> 16);
  }
  memset(o + w, o[w - 1], (size_t)(full - w));
}

PD_LOOPS static void chroma_row(const uint32_t *restrict a,
                                const uint32_t *restrict c,
                                uint8_t *restrict u, uint8_t *restrict v, int w,
                                int full) {
#define CHROMA(i, p, q)                                                       \
  do {                                                                        \
    uint32_t rb = (a[p] & 0xff00ff) + (a[q] & 0xff00ff) + (c[p] & 0xff00ff) + \
                  (c[q] & 0xff00ff);                                          \
    uint32_t gs = ((a[p] >> 8) & 255) + ((a[q] >> 8) & 255) +                 \
                  ((c[p] >> 8) & 255) + ((c[q] >> 8) & 255);                  \
    int r = (int)(rb >> 16), g = (int)gs, b = (int)(rb & 0xffff);             \
    u[i] = (uint8_t)((-9719 * r - 19081 * g + 28800 * b + (128 << 18) +       \
                      (1 << 17)) >> 18);                                      \
    v[i] = (uint8_t)((28800 * r - 24116 * g - 4684 * b + (128 << 18) +        \
                      (1 << 17)) >> 18);                                      \
  } while (0)
  int half = w / 2, last = w - 1;
  for (int x = 0; x < half; x++) CHROMA(x, 2 * x, 2 * x + 1);
  if (half < full) CHROMA(half, last, last);
#undef CHROMA
  for (int x = half + 1; x < full; x++) {
    u[x] = u[half];
    v[x] = v[half];
  }
}

/* Encodes ARGB pixels as a VP8 key frame. */
static int vp8_encode(const uint32_t *argb, uint32_t w, uint32_t h,
                      const pd_options *o, pd_buf *out) {
  pthread_once(&g_vonce, init_vp8_tabs);
  venc E;
  memset(&E, 0, sizeof(E));
  int quality = o ? o->quality : 90;
  quality = quality < 1 ? 1 : quality > 100 ? 100 : quality;
  E.effort = o ? o->effort : 6;
  E.effort = E.effort < 0 ? 0 : E.effort > 9 ? 9 : E.effort;
  E.threads = o ? o->threads : 0;
  E.w = (int)w;
  E.h = (int)h;
  E.mbw = (E.w + 15) >> 4;
  E.mbh = (E.h + 15) >> 4;
  E.ys = (size_t)E.mbw * 16;
  E.uvs = (size_t)E.mbw * 8;
  E.nseg = E.effort >= 2 ? 4 : 1;
  E.i4modes = E.effort == 0 ? 0 : E.effort < 3 ? 4 : 10;
  E.rdq = E.effort >= 4;
  size_t yn = E.ys * E.mbh * 16, un = E.uvs * E.mbh * 8;
  E.sy = (uint8_t *)malloc(yn);
  E.su = (uint8_t *)malloc(un);
  E.sv = (uint8_t *)malloc(un);
  E.ry = (uint8_t *)malloc(yn);
  E.ru = (uint8_t *)malloc(un);
  E.rv = (uint8_t *)malloc(un);
  E.mb = (vmb *)calloc((size_t)E.mbw * E.mbh, sizeof(vmb));
  E.tnz = (uint8_t *)malloc((size_t)E.mbw * 9);
  E.it = (uint8_t *)malloc((size_t)E.mbw * 4);
  E.prog = (int *)calloc((size_t)E.mbh, sizeof(int));
  uint32_t(*st)[2] = (uint32_t(*)[2])malloc(sizeof(uint32_t) * 2 * 1056);
  uint8_t upd[1056];
  int err = PD_ERR_NOMEM;
  if (!E.sy || !E.su || !E.sv || !E.ry || !E.ru || !E.rv || !E.mb || !E.tnz ||
      !E.it || !E.prog || !st)
    goto done;
  /* RGB -> YUV 4:2:0 (BT.601), edges replicated to whole macroblocks */
  for (int y = 0; y < E.mbh * 16; y++)
    luma_row(argb + (size_t)(y < E.h ? y : E.h - 1) * w,
             E.sy + (size_t)y * E.ys, E.w, E.mbw * 16);
  for (int y = 0; y < E.mbh * 8; y++) {
    int y0 = 2 * y < E.h ? 2 * y : E.h - 1;
    int y1 = 2 * y + 1 < E.h ? 2 * y + 1 : E.h - 1;
    chroma_row(argb + (size_t)y0 * w, argb + (size_t)y1 * w,
               E.su + (size_t)y * E.uvs, E.sv + (size_t)y * E.uvs, E.w,
               E.mbw * 8);
  }
  venc_sharp_yuv(&E, argb);
  venc_segments(&E, quality);
  memcpy(E.prob, default_coeff_probs, sizeof(E.prob));
  /* rows above a partial band must read the same values on every run */
  memset(E.ry, 128, yn);
  memset(E.ru, 128, un);
  memset(E.rv, 128, un);
  E.py0 = 0;
  E.py1 = E.mbh;
  if (E.effort >= 5 && E.effort < 8 && E.mbh > 8) {
    /* a quarter of the rows gives nearly the same token statistics */
    int band = E.mbh / 4 < 4 ? 4 : E.mbh / 4;
    E.py0 = (E.mbh - band) / 2;
    E.py1 = E.py0 + band;
  }
  venc_pass(&E);
  venc_stats(&E, st);
  venc_probs(&E, st, upd);
  E.py0 = 0;
  E.py1 = E.mbh;
  if (E.effort >= 5) {
    venc_pass(&E);
    memcpy(E.prob, default_coeff_probs, sizeof(E.prob));
    venc_stats(&E, st);
    venc_probs(&E, st, upd);
  }
  int level = E.effort >= 1 ? venc_pick_filter(&E) : 0;
  err = venc_write(&E, upd, level, out);
done:
  free(st);
  venc_free(&E);
  return err;
}

/* ALPH chunk payload: VP8L-compressed alpha, best of the tried filters. */
static int alph_encode(const uint32_t *argb, uint32_t w, uint32_t h,
                       const pd_options *o, pd_buf *out) {
  size_t n = (size_t)w * h;
  uint8_t *a = (uint8_t *)malloc(n);
  uint32_t *img = (uint32_t *)malloc(4 * n);
  int err = PD_ERR_NOMEM;
  if (!a || !img) goto done;
  for (size_t i = 0; i < n; i++) a[i] = (uint8_t)(argb[i] >> 24);
  int effort = o ? o->effort : 6;
  int nf = effort >= 4 ? 4 : 2;
  static const int order[4] = {0, 3, 1, 2};
  size_t best = SIZE_MAX;
  for (int fi = 0; fi < nf; fi++) {
    int f = order[fi];
    for (uint32_t y = 0; y < h; y++) {
      const uint8_t *row = a + (size_t)y * w, *up = y ? row - w : NULL;
      for (uint32_t x = 0; x < w; x++) {
        int pred;
        if (f == 0)
          pred = 0;
        else if (!up)
          pred = x ? row[x - 1] : 0;
        else if (f == 1)
          pred = x ? row[x - 1] : up[0];
        else if (f == 2)
          pred = up[x];
        else
          pred = x ? clip255(row[x - 1] + up[x] - up[x - 1]) : up[0];
        img[(size_t)y * w + x] = (uint32_t)(uint8_t)(row[x] - pred) << 8;
      }
    }
    pd_options lo;
    if (o)
      lo = *o;
    else
      memset(&lo, 0, sizeof(lo));
    lo.lossless = 1;
    pd_buf bs = {0};
    err = vp8l_encode(img, w, h, &lo, &bs);
    if (err) {
      pd_buf_free(&bs);
      goto done;
    }
    if (bs.n - 5 + 1 < best) {
      best = bs.n - 5 + 1;
      out->n = 0;
      if (pd_buf_u8(out, (uint8_t)(1 | f << 2)) ||
          pd_buf_put(out, bs.p + 5, bs.n - 5)) {
        pd_buf_free(&bs);
        err = PD_ERR_NOMEM;
        goto done;
      }
    }
    pd_buf_free(&bs);
  }
  err = PD_OK;
done:
  free(a);
  free(img);
  return err;
}

static int put_chunk(pd_buf *b, const char *tag, const uint8_t *d, size_t n) {
  if (pd_buf_put(b, tag, 4) || pd_buf_le32(b, (uint32_t)n) ||
      pd_buf_put(b, d, n))
    return PD_ERR_NOMEM;
  if ((n & 1) && pd_buf_u8(b, 0)) return PD_ERR_NOMEM;
  return PD_OK;
}

static int encode_bits(const uint32_t *argb, uint32_t w, uint32_t h,
                       const pd_options *o, int lossy, int alpha, pd_buf *bs,
                       pd_buf *al) {
  if (!lossy) return vp8l_encode(argb, w, h, o, bs);
  if (w > 16383 || h > 16383) return PD_ERR_LIMIT;
  int err = vp8_encode(argb, w, h, o, bs);
  if (!err && alpha) err = alph_encode(argb, w, h, o, al);
  return err;
}

int pd_webp_encode(const pd_image *img, const pd_options *o, pd_buf *out) {
  if (!img || !img->pixels || !img->width || !img->height || !out)
    return PD_ERR_ARG;
  if (img->width > 16384 || img->height > 16384) return PD_ERR_LIMIT;
  pd_image tmp;
  const pd_image *src = img;
  int err;
  memset(&tmp, 0, sizeof(tmp));
  if (img->depth != 8 || img->channels < 3) {
    if ((err = pd_image_convert(img, 4, 8, &tmp))) return err;
    src = &tmp;
  }
  uint32_t w = img->width, h = img->height;
  size_t n = (size_t)w * h;
  uint32_t *argb = (uint32_t *)malloc(4 * n);
  if (!argb) {
    pd_image_free(&tmp);
    return PD_ERR_NOMEM;
  }
  int alpha = 0;
  const uint32_t ch = src->channels;
  for (size_t i = 0; i < n; i++) {
    const uint8_t *p = src->pixels + ch * i;
    uint32_t a = ch == 4 ? p[3] : 255;
    argb[i] = a << 24 | (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
    alpha |= a != 255;
  }
  pd_image_free(&tmp);
  const int lossy = o && !o->lossless;
  pd_buf bs = {0}, al = {0};
  err = encode_bits(argb, w, h, o, lossy, alpha, &bs, &al);
  free(argb);
  if (err) {
    pd_buf_free(&bs);
    pd_buf_free(&al);
    return err;
  }
  int icc = img->icc && img->icc_len && !(o && o->strip);
  int ext = icc || (lossy && alpha);
  size_t total = 4 + 8 + bs.n + (bs.n & 1);
  if (ext) total += 18;
  if (icc) total += 8 + img->icc_len + (img->icc_len & 1);
  if (al.n) total += 8 + al.n + (al.n & 1);
  err = PD_ERR_LIMIT;
  if (total > 0xfffffff0u) goto fail;
  err = PD_ERR_NOMEM;
  if (pd_buf_put(out, "RIFF", 4) || pd_buf_le32(out, (uint32_t)total) ||
      pd_buf_put(out, "WEBP", 4))
    goto fail;
  if (ext) {
    uint8_t x[10] = {0};
    x[0] = (uint8_t)((icc ? 0x20 : 0) | (alpha ? 0x10 : 0));
    x[4] = (uint8_t)(w - 1);
    x[5] = (uint8_t)((w - 1) >> 8);
    x[6] = (uint8_t)((w - 1) >> 16);
    x[7] = (uint8_t)(h - 1);
    x[8] = (uint8_t)((h - 1) >> 8);
    x[9] = (uint8_t)((h - 1) >> 16);
    if (put_chunk(out, "VP8X", x, 10)) goto fail;
    if (icc && put_chunk(out, "ICCP", img->icc, img->icc_len)) goto fail;
  }
  if (al.n && put_chunk(out, "ALPH", al.p, al.n)) goto fail;
  if (put_chunk(out, lossy ? "VP8 " : "VP8L", bs.p, bs.n)) goto fail;
  err = PD_OK;
fail:
  pd_buf_free(&bs);
  pd_buf_free(&al);
  return err;
}

typedef struct {
  uint32_t r[4]; /* x, y, w, h; x and y even */
  uint32_t duration;
  int blend, try_both;
  uint32_t *px, *alt; /* blend variant when try_both, else the one to use */
  pd_buf bs, al;
  int err;
} wframe;

typedef struct {
  wframe *f;
  pd_options o;
  int lossy;
} wctx;

static int has_alpha(const uint32_t *px, size_t n) {
  for (size_t i = 0; i < n; i++)
    if ((px[i] >> 24) != 255) return 1;
  return 0;
}

static void wframe_encode(void *vctx, int i) {
  wctx *c = (wctx *)vctx;
  wframe *f = &c->f[i];
  size_t n = (size_t)f->r[2] * f->r[3];
  f->err = encode_bits(f->px, f->r[2], f->r[3], &c->o, c->lossy,
                       has_alpha(f->px, n), &f->bs, &f->al);
  if (f->err || !f->try_both) return;
  pd_buf bs = {0}, al = {0};
  f->err = encode_bits(f->alt, f->r[2], f->r[3], &c->o, c->lossy,
                       has_alpha(f->alt, n), &bs, &al);
  if (!f->err && bs.n + al.n < f->bs.n + f->al.n) {
    pd_buf_free(&f->bs);
    pd_buf_free(&f->al);
    f->bs = bs;
    f->al = al;
    f->blend = 1;
    return;
  }
  pd_buf_free(&bs);
  pd_buf_free(&al);
}

PD_INLINE int argb_same(uint32_t a, uint32_t b) {
  return a == b || (!(a >> 24) && !(b >> 24));
}

static void argb_box(const uint32_t *a, const uint32_t *b, uint32_t w,
                     uint32_t h, uint32_t *r) {
  uint32_t x0 = w, y0 = h, x1 = 0, y1 = 0;
  for (uint32_t y = 0; y < h; y++) {
    const uint32_t *pa = a + (size_t)y * w, *pb = b + (size_t)y * w;
    uint32_t l = 0, rr = w;
    while (l < w && argb_same(pa[l], pb[l])) l++;
    if (l == w) continue;
    while (argb_same(pa[rr - 1], pb[rr - 1])) rr--;
    if (l < x0) x0 = l;
    if (rr - 1 > x1) x1 = rr - 1;
    if (y < y0) y0 = y;
    y1 = y;
  }
  if (x0 > x1) x0 = x1 = y0 = y1 = 0;
  x0 &= ~1u;
  y0 &= ~1u;
  r[0] = x0;
  r[1] = y0;
  r[2] = x1 - x0 + 1;
  r[3] = y1 - y0 + 1;
}

/* Blending can only keep unchanged pixels if every changed one is opaque. */
static int wframe_cut(wframe *f, const uint32_t *cur, const uint32_t *shown,
                      uint32_t cw, int lossy, int both) {
  size_t n = (size_t)f->r[2] * f->r[3];
  uint32_t *plain = (uint32_t *)malloc(n * 4);
  uint32_t *bl = (uint32_t *)malloc(n * 4);
  if (!plain || !bl) {
    free(plain);
    free(bl);
    return PD_ERR_NOMEM;
  }
  int can_blend = 1;
  for (uint32_t y = 0; y < f->r[3]; y++)
    for (uint32_t x = 0; x < f->r[2]; x++) {
      size_t s = (size_t)(f->r[1] + y) * cw + f->r[0] + x;
      size_t d = (size_t)y * f->r[2] + x;
      uint32_t c = cur[s];
      plain[d] = c;
      if (argb_same(c, shown[s]))
        bl[d] = lossy ? c & 0xffffff : 0;
      else {
        bl[d] = c;
        can_blend &= (c >> 24) == 255;
      }
    }
  if (can_blend && both) {
    f->px = plain;
    f->alt = bl;
    f->try_both = 1;
  } else if (can_blend) {
    f->px = bl;
    f->blend = 1;
    free(plain);
  } else {
    f->px = plain;
    free(bl);
  }
  return PD_OK;
}

static void put24(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
  p[2] = (uint8_t)(v >> 16);
}

static int write_webp_anim(pd_buf *out, const pd_anim *a, const wframe *fr,
                           int nfr, int lossy, int icc) {
  int alpha = 0;
  size_t total = 4 + 18 + 14;
  for (int i = 0; i < nfr; i++) {
    const wframe *f = &fr[i];
    alpha |= f->al.n || f->blend ||
             has_alpha(f->px, (size_t)f->r[2] * f->r[3]);
    total += 8 + 16 + 8 + f->bs.n + (f->bs.n & 1);
    if (f->al.n) total += 8 + f->al.n + (f->al.n & 1);
  }
  if (icc) total += 8 + a->icc_len + (a->icc_len & 1);
  if (total > 0xfffffff0u) return PD_ERR_LIMIT;
  uint8_t x[10] = {0};
  x[0] = (uint8_t)(0x02 | (icc ? 0x20 : 0) | (alpha ? 0x10 : 0));
  put24(x + 4, a->width - 1);
  put24(x + 7, a->height - 1);
  uint32_t loop = a->loop > 65535 ? 65535 : a->loop;
  uint8_t anim[6] = {0, 0, 0, 0, (uint8_t)loop, (uint8_t)(loop >> 8)};
  if (pd_buf_put(out, "RIFF", 4) || pd_buf_le32(out, (uint32_t)total) ||
      pd_buf_put(out, "WEBP", 4) || put_chunk(out, "VP8X", x, 10) ||
      (icc && put_chunk(out, "ICCP", a->icc, a->icc_len)) ||
      put_chunk(out, "ANIM", anim, 6))
    return PD_ERR_NOMEM;
  for (int i = 0; i < nfr; i++) {
    const wframe *f = &fr[i];
    size_t sz = 16 + 8 + f->bs.n + (f->bs.n & 1);
    if (f->al.n) sz += 8 + f->al.n + (f->al.n & 1);
    uint8_t h[16];
    put24(h, f->r[0] / 2);
    put24(h + 3, f->r[1] / 2);
    put24(h + 6, f->r[2] - 1);
    put24(h + 9, f->r[3] - 1);
    put24(h + 12, f->duration);
    h[15] = (uint8_t)(f->blend ? 0 : 2);
    if (pd_buf_put(out, "ANMF", 4) || pd_buf_le32(out, (uint32_t)sz) ||
        pd_buf_put(out, h, 16) ||
        (f->al.n && put_chunk(out, "ALPH", f->al.p, f->al.n)) ||
        put_chunk(out, lossy ? "VP8 " : "VP8L", f->bs.p, f->bs.n))
      return PD_ERR_NOMEM;
  }
  return PD_OK;
}

int pd_webp_encode_anim(const pd_anim *a, const pd_options *o, pd_buf *out) {
  if (!a->count || !a->width || !a->height) return PD_ERR_ARG;
  if (a->width > 16384 || a->height > 16384) return PD_ERR_LIMIT;
  pd_options dflt;
  pd_options_default(&dflt);
  if (!o) o = &dflt;
  const int lossy = !o->lossless;
  uint32_t cw = a->width, ch = a->height;
  size_t npix = (size_t)cw * ch;
  wframe *fr = (wframe *)calloc(a->count, sizeof(wframe));
  uint32_t *shown = (uint32_t *)calloc(npix, 4);
  uint32_t *cur = (uint32_t *)malloc(npix * 4);
  int nfr = 0, err = PD_OK;
  if (!fr || !shown || !cur) {
    err = PD_ERR_NOMEM;
    goto done;
  }
  for (uint32_t i = 0; i < a->count; i++) {
    pd_image tmp;
    const uint8_t *px;
    if ((err = pd_anim_rgba(a, i, &tmp, &px))) goto done;
    for (size_t k = 0; k < npix; k++, px += 4)
      cur[k] = (uint32_t)px[3] << 24 | (uint32_t)px[0] << 16 |
               (uint32_t)px[1] << 8 | px[2];
    pd_image_free(&tmp);
    uint32_t dur = a->frames[i].duration;
    if (dur > 0xffffff) dur = 0xffffff;
    wframe *prev = nfr ? &fr[nfr - 1] : NULL;
    if (prev && prev->duration + dur <= 0xffffff &&
        !memcmp(cur, shown, npix * 4)) {
      prev->duration += dur;
      continue;
    }
    wframe *f = &fr[nfr++];
    argb_box(shown, cur, cw, ch, f->r);
    f->duration = dur;
    if ((err = wframe_cut(f, cur, shown, cw, lossy, !lossy && o->effort >= 7)))
      goto done;
    uint32_t *t = shown;
    shown = cur;
    cur = t;
  }
  wctx ctx = {fr, *o, lossy};
  if (nfr > 1) ctx.o.threads = 1;
  pd_parallel_for(nfr, o->threads, wframe_encode, &ctx);
  for (int i = 0; i < nfr; i++)
    if (fr[i].err) {
      err = fr[i].err;
      goto done;
    }
  err = write_webp_anim(out, a, fr, nfr, lossy,
                        a->icc && a->icc_len && !o->strip);
done:
  free(shown);
  free(cur);
  for (int i = 0; fr && i < nfr; i++) {
    free(fr[i].px);
    free(fr[i].alt);
    pd_buf_free(&fr[i].bs);
    pd_buf_free(&fr[i].al);
  }
  free(fr);
  return err;
}

static int has_lossy_chunk(const uint8_t *p, const uint8_t *end, int top) {
  while (end - p >= 8) {
    uint32_t sz = pd_rd_le32(p + 4);
    if (sz > (size_t)(end - p - 8)) break;
    if (!memcmp(p, "VP8 ", 4)) return 1;
    if (top && !memcmp(p, "ANMF", 4) && sz > 16 &&
        has_lossy_chunk(p + 8 + 16, p + 8 + sz, 0))
      return 1;
    p += 8 + (size_t)sz + (sz & 1);
  }
  return 0;
}

/* Lossless sources stay lossless. */
int pd_webp_optimize(const uint8_t *d, size_t n, const pd_options *o,
                     pd_buf *out) {
  pd_anim a;
  int err = pd_webp_decode_anim(d, n, &a);
  if (err) return err;
  pd_options eo = *o;
  if (n >= 12 && !has_lossy_chunk(d + 12, d + n, 1)) eo.lossless = 1;
  if (a.count > 1) {
    err = pd_webp_encode_anim(&a, &eo, out);
  } else {
    pd_image *img = &a.frames[0].image;
    img->icc = a.icc;
    img->icc_len = a.icc_len;
    a.icc = NULL;
    a.icc_len = 0;
    err = pd_webp_encode(img, &eo, out);
  }
  pd_anim_free(&a);
  return err;
}
