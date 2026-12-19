#include <SDL2/SDL.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define START_ADDRESS 0x200
#define MEMORY_SIZE 4096
#define VIDEO_WIDTH 64
#define VIDEO_HEIGHT 32
#define FONTSET_START_ADDRESS 0x050

typedef struct {
    uint8_t registers[16];
    uint8_t memory[MEMORY_SIZE];
    uint16_t index;
    uint16_t pc;
    uint16_t stack[16];
    uint8_t sp;
    uint8_t delayTimer;
    uint8_t soundTimer;
    uint8_t keypad[16];
    uint32_t video[VIDEO_WIDTH * VIDEO_HEIGHT];
    uint16_t opcode;
    int waitingForKey;
} Chip8;

typedef struct {
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *texture;
} Platform;

static const uint8_t FONTSET[80] = {
    0xF0, 0x90, 0x90, 0x90, 0xF0, // 0
	0x20, 0x60, 0x20, 0x20, 0x70, // 1
	0xF0, 0x10, 0xF0, 0x80, 0xF0, // 2
	0xF0, 0x10, 0xF0, 0x10, 0xF0, // 3
	0x90, 0x90, 0xF0, 0x10, 0x10, // 4
	0xF0, 0x80, 0xF0, 0x10, 0xF0, // 5
	0xF0, 0x80, 0xF0, 0x90, 0xF0, // 6
	0xF0, 0x10, 0x20, 0x40, 0x40, // 7
	0xF0, 0x90, 0xF0, 0x90, 0xF0, // 8
	0xF0, 0x90, 0xF0, 0x10, 0xF0, // 9
	0xF0, 0x90, 0xF0, 0x90, 0x90, // A
	0xE0, 0x90, 0xE0, 0x90, 0xE0, // B
	0xF0, 0x80, 0x80, 0x80, 0xF0, // C
	0xE0, 0x90, 0x90, 0x90, 0xE0, // D
	0xF0, 0x80, 0xF0, 0x80, 0xF0, // E
	0xF0, 0x80, 0xF0, 0x80, 0x80  // F
};

static void initialize(Chip8 *c)
{
    memset(c, 0, sizeof(*c));
    c->pc = START_ADDRESS;
    memcpy(&c->memory[FONTSET_START_ADDRESS], FONTSET, sizeof(FONTSET));
}

static int loadROM(const char *path, Chip8 *c)
{
    FILE *file = fopen(path, "rb");
    long size;

    if (!file) {
        fprintf(stderr, "Could not open ROM: %s\n", path);
        return 0;
    }

    if (fseek(file, 0, SEEK_END) != 0 ||
        (size = ftell(file)) < 0 ||
        size > MEMORY_SIZE - START_ADDRESS ||
        fseek(file, 0, SEEK_SET) != 0) {
        fprintf(stderr, "Invalid ROM size or read error.\n");
        fclose(file);
        return 0;
    }

    if (fread(&c->memory[START_ADDRESS], 1, (size_t)size, file) != (size_t)size) {
        fprintf(stderr, "Could not read ROM.\n");
        fclose(file);
        return 0;
    }

    fclose(file);
    return 1;
}

static void skipNext(Chip8 *c)
{
    c->pc += 2;
}

static void executeOpcode(Chip8 *c)
{
    uint8_t x = (c->opcode >> 8) & 0x0F;
    uint8_t y = (c->opcode >> 4) & 0x0F;
    uint8_t kk = c->opcode & 0xFF;
    uint16_t nnn = c->opcode & 0x0FFF;
    uint8_t n = c->opcode & 0x0F;

    switch (c->opcode & 0xF000) {
    case 0x0000:
        if (c->opcode == 0x00E0) {
            memset(c->video, 0, sizeof(c->video));
        } else if (c->opcode == 0x00EE) {
            if (c->sp == 0) {
                fprintf(stderr, "Stack underflow at PC 0x%03X\n", c->pc - 2);
                return;
            }
            c->pc = c->stack[--c->sp];
        }
        break;

    case 0x1000:
        c->pc = nnn;
        break;

    case 0x2000:
        if (c->sp == 16) {
            fprintf(stderr, "Stack overflow at PC 0x%03X\n", c->pc - 2);
            return;
        }
        c->stack[c->sp++] = c->pc;
        c->pc = nnn;
        break;

    case 0x3000:
        if (c->registers[x] == kk) skipNext(c);
        break;

    case 0x4000:
        if (c->registers[x] != kk) skipNext(c);
        break;

    case 0x5000:
        if (n == 0 && c->registers[x] == c->registers[y]) skipNext(c);
        break;

    case 0x6000:
        c->registers[x] = kk;
        break;

    case 0x7000:
        c->registers[x] += kk;
        break;

    case 0x8000: {
        uint8_t vx = c->registers[x];
        uint8_t vy = c->registers[y];

        switch (n) {
        case 0x0:
            c->registers[x] = vy;
            break;
        case 0x1:
            c->registers[x] = vx | vy;
            break;
        case 0x2:
            c->registers[x] = vx & vy;
            break;
        case 0x3:
            c->registers[x] = vx ^ vy;
            break;
        case 0x4: {
            uint16_t sum = vx + vy;
            c->registers[0xF] = sum > 0xFF;
            c->registers[x] = (uint8_t)sum;
            break;
        }
        case 0x5:
            c->registers[0xF] = vx >= vy;
            c->registers[x] = vx - vy;
            break;
        case 0x6:
            c->registers[0xF] = vx & 1;
            c->registers[x] = vx >> 1;
            break;
        case 0x7:
            c->registers[0xF] = vy >= vx;
            c->registers[x] = vy - vx;
            break;
        case 0xE:
            c->registers[0xF] = (vx >> 7) & 1;
            c->registers[x] = vx << 1;
            break;
        }
        break;
    }

    case 0x9000:
        if (n == 0 && c->registers[x] != c->registers[y]) skipNext(c);
        break;

    case 0xA000:
        c->index = nnn;
        break;

    case 0xB000:
        c->pc = nnn + c->registers[0];
        break;

    case 0xC000:
        c->registers[x] = (uint8_t)(rand() & kk);
        break;

    case 0xD000: {
        uint8_t startX = c->registers[x] % VIDEO_WIDTH;
        uint8_t startY = c->registers[y] % VIDEO_HEIGHT;
        c->registers[0xF] = 0;

        if ((uint32_t)c->index + n > MEMORY_SIZE) {
            fprintf(stderr, "Sprite is outside memory.\n");
            break;
        }

        for (uint8_t row = 0; row < n; row++) {
            uint8_t sprite = c->memory[c->index + row];

            for (uint8_t col = 0; col < 8; col++) {
                if (sprite & (0x80 >> col)) {
                    unsigned px = (startX + col) % VIDEO_WIDTH;
                    unsigned py = (startY + row) % VIDEO_HEIGHT;
                    uint32_t *pixel = &c->video[py * VIDEO_WIDTH + px];

                    if (*pixel) c->registers[0xF] = 1;
                    *pixel ^= 0xFFFFFFFFu;
                }
            }
        }
        break;
    }

    case 0xE000:
        if (kk == 0x9E) {
            uint8_t key = c->registers[x];
            if (key < 16 && c->keypad[key]) skipNext(c);
        } else if (kk == 0xA1) {
            uint8_t key = c->registers[x];
            if (key >= 16 || !c->keypad[key]) skipNext(c);
        }
        break;

    case 0xF000:
        switch (kk) {
        case 0x07:
            c->registers[x] = c->delayTimer;
            break;
        case 0x0A: {
            int found = 0;
            for (int key = 0; key < 16; key++) {
                if (c->keypad[key]) {
                    c->registers[x] = (uint8_t)key;
                    found = 1;
                    break;
                }
            }
            if (!found) {
                c->pc -= 2;
                c->waitingForKey = 1;
            } else {
                c->waitingForKey = 0;
            }
            break;
        }
        case 0x15:
            c->delayTimer = c->registers[x];
            break;
        case 0x18:
            c->soundTimer = c->registers[x];
            break;
        case 0x1E:
            c->index += c->registers[x];
            break;
        case 0x29:
            c->index = FONTSET_START_ADDRESS + 5 * c->registers[x];
            break;
        case 0x33: {
            uint8_t value = c->registers[x];
            c->memory[c->index] = value / 100;
            c->memory[c->index + 1] = (value / 10) % 10;
            c->memory[c->index + 2] = value % 10;
            break;
        }
        case 0x55:
            for (uint8_t i = 0; i <= x; i++)
                c->memory[c->index + i] = c->registers[i];
            break;
        case 0x65:
            for (uint8_t i = 0; i <= x; i++)
                c->registers[i] = c->memory[c->index + i];
            break;
        }
        break;
    }
}

static int cycle(Chip8 *c)
{
    if (c->pc >= MEMORY_SIZE - 1) {
        fprintf(stderr, "Program counter outside memory: 0x%03X\n", c->pc);
        return 0;
    }

    c->opcode = (c->memory[c->pc] << 8) | c->memory[c->pc + 1];
    c->pc += 2;
    executeOpcode(c);
    return 1;
}

static void updateTimers(Chip8 *c)
{
    if (c->delayTimer) c->delayTimer--;
    if (c->soundTimer) c->soundTimer--;
}

static int platformInit(Platform *p, int scale)
{
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO) != 0) {
        fprintf(stderr, "SDL init failed: %s\n", SDL_GetError());
        return 0;
    }

    p->window = SDL_CreateWindow(
        "CHIP-8 Emulator",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        VIDEO_WIDTH * scale, VIDEO_HEIGHT * scale,
        SDL_WINDOW_SHOWN
    );

    if (!p->window) {
        fprintf(stderr, "Window creation failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 0;
    }

    p->renderer = SDL_CreateRenderer(p->window, -1, SDL_RENDERER_ACCELERATED);
    if (!p->renderer) {
        fprintf(stderr, "Renderer creation failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(p->window);
        SDL_Quit();
        return 0;
    }

    p->texture = SDL_CreateTexture(
        p->renderer, SDL_PIXELFORMAT_ARGB8888,
        SDL_TEXTUREACCESS_STREAMING, VIDEO_WIDTH, VIDEO_HEIGHT
    );

    if (!p->texture) {
        fprintf(stderr, "Texture creation failed: %s\n", SDL_GetError());
        SDL_DestroyRenderer(p->renderer);
        SDL_DestroyWindow(p->window);
        SDL_Quit();
        return 0;
    }

    return 1;
}

static void platformClose(Platform *p)
{
    SDL_DestroyTexture(p->texture);
    SDL_DestroyRenderer(p->renderer);
    SDL_DestroyWindow(p->window);
    SDL_Quit();
}

static int mapKey(SDL_Keycode key)
{
    switch (key) {
    case SDLK_x: return 0x0;
    case SDLK_1: return 0x1;
    case SDLK_2: return 0x2;
    case SDLK_3: return 0x3;
    case SDLK_q: return 0x4;
    case SDLK_w: return 0x5;
    case SDLK_e: return 0x6;
    case SDLK_a: return 0x7;
    case SDLK_s: return 0x8;
    case SDLK_d: return 0x9;
    case SDLK_z: return 0xA;
    case SDLK_c: return 0xB;
    case SDLK_4: return 0xC;
    case SDLK_r: return 0xD;
    case SDLK_f: return 0xE;
    case SDLK_v: return 0xF;
    default: return -1;
    }
}

static int processInput(Chip8 *c)
{
    SDL_Event event;

    while (SDL_PollEvent(&event)) {
        if (event.type == SDL_QUIT) return 1;

        if (event.type == SDL_KEYDOWN || event.type == SDL_KEYUP) {
            if (event.type == SDL_KEYDOWN && event.key.keysym.sym == SDLK_ESCAPE)
                return 1;

            int key = mapKey(event.key.keysym.sym);
            if (key != -1)
                c->keypad[key] = event.type == SDL_KEYDOWN;
        }
    }

    return 0;
}

static void render(Platform *p, const Chip8 *c)
{
    SDL_UpdateTexture(p->texture, NULL, c->video,
                      VIDEO_WIDTH * sizeof(uint32_t));
    SDL_RenderClear(p->renderer);
    SDL_RenderCopy(p->renderer, p->texture, NULL, NULL);
    SDL_RenderPresent(p->renderer);
}

int main(int argc, char **argv)
{
    int scale = 10;
    int cycleDelay = 2;
    Chip8 chip;
    Platform platform = {0};

    if (argc < 2 || argc > 4) {
        fprintf(stderr, "Usage: %s ROM [scale] [cycle-delay-ms]\n", argv[0]);
        return EXIT_FAILURE;
    }

    if (argc >= 3) scale = atoi(argv[2]);
    if (argc >= 4) cycleDelay = atoi(argv[3]);

    if (scale < 1 || scale > 40 || cycleDelay < 1) {
        fprintf(stderr, "Scale must be 1-40 and delay must be at least 1 ms.\n");
        return EXIT_FAILURE;
    }

    srand((unsigned int)time(NULL));
    initialize(&chip);

    if (!loadROM(argv[1], &chip)) return EXIT_FAILURE;
    if (!platformInit(&platform, scale)) return EXIT_FAILURE;

    Uint32 lastCycle = SDL_GetTicks();
    Uint32 lastTimer = lastCycle;
    int quit = 0;

    while (!quit) {
        quit = processInput(&chip);
        Uint32 now = SDL_GetTicks();

        if (!quit && now - lastCycle >= (Uint32)cycleDelay) {
            lastCycle = now;

            if (!chip.waitingForKey ||
                memchr(chip.keypad, 1, sizeof(chip.keypad)) != NULL) {
                if (!cycle(&chip)) quit = 1;
            }

            render(&platform, &chip);
        }

        if (now - lastTimer >= 1000 / 60) {
            lastTimer = now;
            updateTimers(&chip);
        }

        SDL_Delay(1);
    }

    platformClose(&platform);
    return EXIT_SUCCESS;
}
