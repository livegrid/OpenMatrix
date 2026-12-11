#include "TOFVisualizer.h"

TOFVisualizer::TOFVisualizer(TOFSensor* tofSensor, Matrix* matrixDisplay) 
    : sensor(tofSensor), matrix(matrixDisplay) {
    // Default range: 100mm (close) to 2000mm (far)
    minDistance = 100;
    maxDistance = 2000;
}

void TOFVisualizer::setMatrix(Matrix* matrixDisplay) {
    matrix = matrixDisplay;
}

void TOFVisualizer::setDistanceRange(int16_t minDist, int16_t maxDist) {
    minDistance = minDist;
    maxDistance = maxDist;
}

float TOFVisualizer::mapFloat(float x, float in_min, float in_max, float out_min, float out_max) {
    return (x - in_min) * (out_max - out_min) / (in_max - in_min) + out_min;
}

uint16_t TOFVisualizer::distanceToColor(int16_t distance) {
    if (distance < 0) {
        // No detection - show black
        return matrix->background->color565(0, 0, 0);
    }
    
    // Constrain distance to range
    if (distance < minDistance) distance = minDistance;
    if (distance > maxDistance) distance = maxDistance;
    
    // Map distance to hue (0-360 degrees)
    // Close = Red (0°), Medium = Yellow/Green (120°), Far = Blue (240°)
    float hue = mapFloat(distance, minDistance, maxDistance, 0, 240);
    
    // Convert HSV to RGB (with full saturation and value)
    float h = hue / 60.0;
    float s = 1.0;
    float v = 1.0;
    
    int i = (int)h;
    float f = h - i;
    float p = v * (1 - s);
    float q = v * (1 - s * f);
    float t = v * (1 - s * (1 - f));
    
    float r, g, b;
    switch (i % 6) {
        case 0: r = v; g = t; b = p; break;
        case 1: r = q; g = v; b = p; break;
        case 2: r = p; g = v; b = t; break;
        case 3: r = p; g = q; b = v; break;
        case 4: r = t; g = p; b = v; break;
        case 5: r = v; g = p; b = q; break;
        default: r = g = b = 0; break;
    }
    
    // Convert to RGB565
    uint8_t r8 = (uint8_t)(r * 255);
    uint8_t g8 = (uint8_t)(g * 255);
    uint8_t b8 = (uint8_t)(b * 255);
    
    return matrix->background->color565(r8, g8, b8);
}

void TOFVisualizer::draw() {
    // Calculate block size dynamically based on display resolution
    // Sensor provides 8x8 zones, so we need to scale to fit the display
    uint8_t displayWidth = matrix->getXResolution();
    uint8_t displayHeight = matrix->getYResolution();
    
    // Calculate block sizes to cover FULL display (sensor is 8x8)
    // For 192x64 display: blockSizeX=24, blockSizeY=8
    uint8_t blockSizeX = displayWidth / 8;
    uint8_t blockSizeY = displayHeight / 8;
    
    // Ensure at least 1 pixel per block
    if (blockSizeX < 1) blockSizeX = 1;
    if (blockSizeY < 1) blockSizeY = 1;
    
    log_v("TOF Visualizer: Display=%dx%d, BlockSize=%dx%d, Rotation=%d°",
          displayWidth, displayHeight, blockSizeX, blockSizeY, sensor->getRotation());
    
    // Use separate X and Y block sizes to fill entire display
    drawWithBlockSizes(blockSizeX, blockSizeY);
}

void TOFVisualizer::rotateCoordinates(uint8_t x, uint8_t y, uint8_t& outX, uint8_t& outY) {
    // Rotate coordinates based on sensor rotation setting
    // For 8x8 grid, valid rotations are 0, 90, 180, 270 degrees
    uint16_t rotation = sensor->getRotation();
    switch (rotation) {
        case 90:
            // 90° clockwise: (x, y) -> (7-y, x)
            outX = 7 - y;
            outY = x;
            break;
        case 180:
            // 180°: (x, y) -> (7-x, 7-y)
            outX = 7 - x;
            outY = 7 - y;
            break;
        case 270:
            // 270° clockwise (90° counter-clockwise): (x, y) -> (y, 7-x)
            outX = y;
            outY = 7 - x;
            break;
        case 0:
        default:
            // No rotation: (x, y) -> (x, y)
            outX = x;
            outY = y;
            break;
    }
}

void TOFVisualizer::drawWithBlockSize(uint8_t blockSize) {
    // Deprecated - use draw() for auto-scaling or drawWithBlockSizes() for custom scaling
    drawWithBlockSizes(blockSize, blockSize);
}

void TOFVisualizer::drawWithBlockSizes(uint8_t blockSizeX, uint8_t blockSizeY) {
    // Check if matrix pointer is valid
    if (!matrix) {
        log_e("TOF Visualizer: Matrix pointer is null!");
        return;
    }
    
    if (!sensor->isActive()) {
        // Sensor not active - clear screen and show error
        log_v("TOF Visualizer: Sensor not active");
        matrix->clearScreen();
        return;
    }
    
    // Clear the background
    matrix->background->fillScreen(matrix->background->color565(0, 0, 0));
    
    // Draw each sensor zone as a block on the matrix
    for (uint8_t y = 0; y < 8; y++) {
        for (uint8_t x = 0; x < 8; x++) {
            // Get distance for this zone
            int16_t distance = sensor->getDistance(x, y);
            
            // Convert distance to color
            uint16_t color = distanceToColor(distance);
            
            // Apply rotation to display coordinates
            uint8_t px, py;
            rotateCoordinates(x, y, px, py);
            
            // Draw block on matrix with separate X and Y sizes
            uint16_t blockX = px * blockSizeX;
            uint16_t blockY = py * blockSizeY;
            
            // Fill the block (now can be non-square to fill full display)
            matrix->background->fillRect(blockX, blockY, blockSizeX, blockSizeY, color);
        }
    }
}

void TOFVisualizer::drawGestureView(const TOFGestureSnapshot& snap) {
    if (!matrix) return;

    auto* gfx = matrix->background;
    const uint16_t dispW = matrix->getXResolution();
    const uint16_t dispH = matrix->getYResolution();
    gfx->fillScreen(gfx->color565(0, 0, 0));

    // Left 64x64 square: 8x8 ToF cells (each 8x8 px)
    const uint8_t cellPx = (dispH >= 64) ? 8 : (dispH / 8);
    const uint16_t bgDim = gfx->color565(14, 18, 30);
    const uint16_t colFgBorder = gfx->color565(40, 220, 90);
    const uint16_t colAbsorb = gfx->color565(240, 160, 20);
    const uint16_t colMoveDot = gfx->color565(0, 235, 255);

    for (uint8_t y = 0; y < 8; y++) {
        for (uint8_t x = 0; x < 8; x++) {
            uint8_t idx = y * 8 + x;
            uint16_t d = snap.cleanDepth[idx];
            uint8_t fl = snap.cellFlags[idx];
            uint16_t bx = x * cellPx;
            uint16_t by = y * cellPx;

            bool isFg = (fl & TOFGestureEngine::kCellFlagFg) != 0;
            bool isMov = (fl & TOFGestureEngine::kCellFlagMoving) != 0;
            bool isAbs = (fl & TOFGestureEngine::kCellFlagAbsorbing) != 0;

            uint16_t fillCol = gfx->color565(0, 0, 0);
            if (d >= 50) {
                fillCol = (!snap.bgReady || isFg) ? distanceToColor((int16_t)d) : bgDim;
            }
            gfx->fillRect(bx, by, cellPx - 1, cellPx - 1, fillCol);

            if (snap.bgReady && isFg) {
                gfx->drawRect(bx, by, cellPx - 1, cellPx - 1, isAbs ? colAbsorb : colFgBorder);
            }
            if (snap.bgReady && isMov) {
                gfx->fillRect(bx + cellPx - 3, by + 1, 2, 2, colMoveDot);
            }
        }
    }

    // Tracked palm / raised centroid dot on heatmap
    if (snap.hasPalmPoint) {
        int cx = (int)(snap.palmX * cellPx);
        int cy = (int)(snap.palmY * cellPx);
        gfx->fillRect(cx - 2, cy - 2, 4, 4, gfx->color565(255, 130, 0));
    }
    if (snap.hasRaisedPoint) {
        int cx = (int)(snap.raisedX * cellPx);
        int cy = (int)(snap.raisedY * cellPx);
        gfx->fillRect(cx - 2, cy - 2, 4, 4, gfx->color565(235, 70, 255));
    }

    if (dispW <= 64) {
        return;  // 64x64 panel: heatmap only
    }

    // Divider line
    const int16_t textX = 70;
    gfx->drawLine(66, 2, 66, dispH - 3, gfx->color565(40, 48, 70));
    gfx->setFont(nullptr);  // Classic crisp 6x8 bitmap font
    gfx->setTextWrap(false);

    if (!snap.bgReady) {
        gfx->setTextSize(2);
        gfx->setTextColor(gfx->color565(90, 160, 255));
        gfx->setCursor(textX, 10);
        gfx->print("CAL BG");

        gfx->setTextSize(1);
        gfx->setTextColor(gfx->color565(180, 195, 220));
        gfx->setCursor(textX, 34);
        gfx->printf("Keep clear %u/%u", (unsigned)snap.calibProgress, (unsigned)snap.calibTarget);

        int barW = dispW - textX - 6;
        int fillW = (snap.calibTarget > 0) ? (barW * snap.calibProgress / snap.calibTarget) : 0;
        gfx->drawRect(textX, 46, barW, 8, gfx->color565(70, 90, 130));
        if (fillW > 2) {
            gfx->fillRect(textX + 1, 47, fillW - 2, 6, gfx->color565(90, 160, 255));
        }
        return;
    }

    // Uppercase display string for pose
    char poseUpper[16];
    const char* src = snap.label ? snap.label : "NONE";
    size_t i = 0;
    for (; i < sizeof(poseUpper) - 1 && src[i]; i++) {
        char c = src[i];
        poseUpper[i] = (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
    }
    poseUpper[i] = '\0';

    // Pick clear color per gesture/pose
    uint16_t mainCol = gfx->color565(180, 200, 230);
    bool hasMotion = (snap.activeMotion != TOFMotionEvent::NONE && snap.motionLabel && snap.motionLabel[0]);
    if (hasMotion) {
        mainCol = gfx->color565(60, 255, 110);  // Vivid green for movement event
    } else if (strcmp(src, "empty") == 0) {
        mainCol = gfx->color565(110, 125, 165);
    } else if (strcmp(src, "person") == 0) {
        mainCol = gfx->color565(60, 210, 255);
    } else if (strcmp(src, "palm") == 0) {
        mainCol = gfx->color565(255, 145, 30);
    } else if (strcmp(src, "raised") == 0) {
        mainCol = gfx->color565(235, 95, 255);
    } else {
        mainCol = gfx->color565(240, 220, 70);
    }

    // Row 1: Big gesture / pose name (12x16 px per char)
    gfx->setTextSize(2);
    gfx->setTextColor(mainCol);
    gfx->setCursor(textX, 6);
    gfx->print(hasMotion ? snap.motionLabel : poseUpper);

    // Row 2: Confidence % + bar
    int confPct = (int)(snap.confidence * 100.0f + 0.5f);
    if (confPct < 0) confPct = 0;
    if (confPct > 100) confPct = 100;

    gfx->setTextSize(1);
    gfx->setTextColor(gfx->color565(220, 230, 245));
    gfx->setCursor(textX, 28);
    gfx->printf("%3d%%", confPct);

    const int barX = textX + 30;
    const int barW = dispW - barX - 6;
    if (barW > 10) {
        int fillW = (barW - 2) * confPct / 100;
        gfx->drawRect(barX, 28, barW, 7, gfx->color565(70, 80, 105));
        if (fillW > 0) {
            gfx->fillRect(barX + 1, 29, fillW, 5, mainCol);
        }
    }

    // Row 3: Secondary info (pose while motion banner active, else FG/MOV counts)
    gfx->setTextColor(gfx->color565(165, 180, 210));
    gfx->setCursor(textX, 41);
    if (hasMotion) {
        gfx->printf("POSE: %s", poseUpper);
    } else {
        gfx->printf("FG:%-2u MOV:%-2u ABS:%u",
                    (unsigned)snap.fgCount,
                    (unsigned)snap.movingCount,
                    (unsigned)snap.absorbingCount);
    }

    // Row 4: Real on-device CNN latency
    gfx->setTextColor(gfx->color565(100, 140, 175));
    gfx->setCursor(textX, 53);
    gfx->printf("CNN: %.2fms", (double)snap.inferUs / 1000.0);
}
