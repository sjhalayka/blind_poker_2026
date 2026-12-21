// Blind Poker (Alpha) - C++ / OpenGL 4.3 core / freeglut / GLEW port of
// hp_glut.exe (2011). See README.md for what was reverse-engineered.
//
// Multiplayer over TCP (Winsock 2): pick "Host a network game" or "Join a
// network game" from the main menu (or start with --host / --join). The
// rules are those of the original; the computer plays better (poker_ai.hpp).




#define _CRT_SECURE_NO_WARNINGS



#include "GL/glew.h"
#include "GL/freeglut.h"
#pragma comment(lib, "freeglut")
#pragma comment(lib, "glew32")


#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>

#include "game.hpp"

namespace {

Game* g_game = nullptr;
int g_window = 0;

void onDisplay() { g_game->display(); }
void onIdle() {
    g_game->tick();
    glutPostRedisplay();
}
void onReshape(int w, int h) { g_game->reshape(w, h); }
void onKeyboard(unsigned char key, int, int) { g_game->keyboard(key); }  // menus only
void onSpecial(int key, int, int) { g_game->special(key); }
void onMouse(int button, int state, int x, int y) { g_game->mouse(button, state, x, y); }
void onMotion(int x, int y) { g_game->motion(x, y); }

void usage(const char* exe) {
    std::cerr << "usage: " << exe << " [--host | --join ADDRESS[:PORT]] [--port N] [--spectate]\n"
              << "       " << "            [--seed N] [--all-ai]\n"
              << "  (no option)      open the main menu\n"
              << "  --host           host a network game; you are 1P, others join as 2P-4P\n"
              << "  --join ADDRESS   join the game hosted at ADDRESS (name or IP)\n"
              << "  --port N         TCP port to host on / connect to (default " << net::kDefaultPort << ")\n"
              << "  --spectate       with --join: watch; the computer plays your seat\n"
              << "  --seed N         deal from a fixed random seed (local game or host)\n"
              << "  --all-ai         let the computer play seat 1P as well (local game or host)\n"
              << "  --seed / --all-ai without --host or --join start a game against the\n"
              << "  computer straight away instead of showing the menu.\n";
}

} // namespace

int main(int argc, char** argv) {
    static Game game;
    g_game = &game;

    glutInit(&argc, argv);
    game.loadSettings();
    bool host = false, spectate = false, quickLocal = false;
    std::string joinAddr;
    long port = net::kDefaultPort;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--seed") && i + 1 < argc) {
            game.setSeed(true, (unsigned)std::strtoul(argv[++i], nullptr, 10));
            quickLocal = true;
        } else if (!std::strcmp(argv[i], "--all-ai")) {
            game.setAllAi(true);
            quickLocal = true;
        } else if (!std::strcmp(argv[i], "--host")) {
            host = true;
        } else if (!std::strcmp(argv[i], "--join") && i + 1 < argc) {
            joinAddr = argv[++i];
            // ADDRESS:PORT (an IPv6 literal with several ':' is left alone; use --port).
            size_t colon = joinAddr.rfind(':');
            if (colon != std::string::npos && joinAddr.find(':') == colon) {
                port = std::strtol(joinAddr.c_str() + colon + 1, nullptr, 10);
                joinAddr.resize(colon);
            }
        } else if (!std::strcmp(argv[i], "--port") && i + 1 < argc) {
            port = std::strtol(argv[++i], nullptr, 10);
        } else if (!std::strcmp(argv[i], "--spectate")) {
            spectate = true;
        } else {
            usage(argv[0]);
            return 1;
        }
    }
    if ((host && !joinAddr.empty()) || port < 1 || port > 65535 || (joinAddr.empty() && spectate)) {
        usage(argv[0]);
        return 1;
    }

    glutInitContextVersion(4, 3);
    glutInitContextProfile(GLUT_CORE_PROFILE);
    glutInitContextFlags(GLUT_FORWARD_COMPATIBLE);
    glutInitDisplayMode(GLUT_RGBA | GLUT_ALPHA | GLUT_DOUBLE | GLUT_DEPTH);
    glutInitWindowPosition(0, 0);
    glutInitWindowSize(game.windowWidth(), game.windowHeight());
    g_window = glutCreateWindow(Game::kWindowTitle);

    glewExperimental = GL_TRUE;
    GLenum err = glewInit();
    if (err != GLEW_OK) {
        std::cerr << "GLEW init failed: " << glewGetErrorString(err) << std::endl;
        return 1;
    }
    glGetError();  // glewInit can leave a harmless GL_INVALID_ENUM behind on core contexts

    if (!GLEW_VERSION_4_3) {
        std::cerr << "OpenGL 4.3 is required." << std::endl;
        return 1;
    }

    // Fixed state, as set up by the original.
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_TRUE);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_BACK);
    glClearColor(0.188235f, 0.423529f, 0.0f, 1.0f);
    glClearDepth(1.0);

    std::cout << "Version: " << glGetString(GL_VERSION) << std::endl;
    std::cout << "Vendor: " << glGetString(GL_VENDOR) << std::endl;

    if (!game.renderer().init()) {
        std::cerr << "Couldn't create the shaders" << std::endl;
        return 1;
    }
    game.reshape(game.windowWidth(), game.windowHeight());
    if (!game.loadTextures()) {
        std::cout << "Couldn't load texture data" << std::endl;
        game.renderer().shutdown();
        return 0;
    }

    // Command line shortcuts; a failure lands on the matching menu screen with
    // the reason, so the player can fix the address or port and try again.
    if (host || !joinAddr.empty()) {
        if (!game.hostOrJoinFromCommandLine(host, joinAddr, (uint16_t)port, spectate))
            std::cerr << "Network error (see the menu)" << std::endl;
    } else if (quickLocal) {
        game.startLocalGame();
    } else {
        game.openMainMenu();
    }

    glutSetOption(GLUT_ACTION_ON_WINDOW_CLOSE, GLUT_ACTION_GLUTMAINLOOP_RETURNS);
    glutReshapeFunc(onReshape);
    glutIdleFunc(onIdle);
    glutDisplayFunc(onDisplay);
    glutKeyboardFunc(onKeyboard);
    glutSpecialFunc(onSpecial);
    glutMouseFunc(onMouse);
    glutMotionFunc(onMotion);
    glutPassiveMotionFunc(onMotion);
    glutIgnoreKeyRepeat(0);
    glutMainLoop();

    game.shutdownNet();
    game.freeTextures();
    game.renderer().shutdown();
    return 0;
}
