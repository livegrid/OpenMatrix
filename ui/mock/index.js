const state = {
    power: false,
    autobrightness: true,
    brightness: 100,
    mode: 0,
    environment: {
        temperature: {
            value: 0,
            history_24h: [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0],
            diff: {
                type: 0,
                value: 0,
                inverse: false
            }
        },
        humidity: {
            value: 0,
            history_24h: [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0],
            diff: {
                type: 0,
                value: 0,
                inverse: false
            }
        },
        co2: {
            value: 0,
            history_24h: [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0],
            diff: {
                type: 0,
                value: 0,
                inverse: false
            }
        }
    },
    effects: {
        selected: 1
    },
    image: {
        selected: 1,
    },
    text: {
        payload: "Hello! 12345",
        size: 0,
    },
    settings: {
        mqtt: {
            status: 0,
            host: 'localhost',
            port: 1883,
            client_id: 'client_id',
            username: 'username',
            password: 'password',
            co2_topic: 'co2',
            matrix_text_topic: 'text',
            show_text: false,
        },
        hass: {
            status: 0,
            show_text: false,
        },
        edmx: {
            protocol: 0,
            multicast: true,
            start_universe: 1,
            start_address: 1,
            mode: 0,
            timeout: 5000,
            udp_enabled: true,
            udp_port: 4510,
        },
        clock: {
            enabled: true,
            format24h: true,
            outline: true,
            autoTimezone: true,
            timezone: 'Europe/Berlin',
            posix: 'CET-1CEST,M3.5.0,M10.5.0/3',
            effect: 0,
            position: 1,
            size: 2,
            color: 0,
            layout: 0,
            meridiem: true,
            customColor: '#40C8FF',
        },
    },
};

const mockTimezones = {
    'UTC': 'UTC0',
    'Europe/Berlin': 'CET-1CEST,M3.5.0,M10.5.0/3',
    'Europe/London': 'GMT0BST,M3.5.0/1,M10.5.0',
    'America/New_York': 'EST5EDT,M3.2.0,M11.1.0',
    'America/Los_Angeles': 'PST8PDT,M3.2.0,M11.1.0',
    'Asia/Kolkata': 'IST-5:30',
    'Asia/Tokyo': 'JST-9',
    'Australia/Sydney': 'AEST-10AEDT,M10.1.0,M4.1.0/3',
};

const images = [
    {
        id: 1,
        name: 'Image 1',
        size: 200,
    },
    {
        id: 2,
        name: 'Image 2.gif',
        size: 200,
    },
    {
        id: 3,
        name: 'Image 3',
        size: 200,
    },
    {
        id: 4,
        name: 'Image 4',
        size: 200,
    },
    {
        id: 5,
        name: 'Image 5',
        size: 200,
    },
];

const wait = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

export default [
    {
        url: '/openmatrix/clock',
        method: 'get',
        response: () => {
            const d = new Date();
            const local = new Intl.DateTimeFormat('sv-SE', {
                timeZone: state.settings.clock.timezone,
                year: 'numeric', month: '2-digit', day: '2-digit',
                hour: '2-digit', minute: '2-digit', second: '2-digit',
            }).format(d);
            return {
                synced: true, ntpSynced: true, wifi: true,
                epoch: Math.floor(d.getTime() / 1000), lastSync: 0,
                local, abbrev: '',
                timezone: state.settings.clock.timezone,
                posix: state.settings.clock.posix,
                autoTimezone: state.settings.clock.autoTimezone,
                detect: state.settings.clock.autoTimezone ? 'ok' : 'idle',
                detectSource: 'ip-api.com',
            };
        }
    },
    {
        url: '/openmatrix/clock/timezones',
        method: 'get',
        response: () => Object.keys(mockTimezones),
    },
    {
        url: '/openmatrix/settings/clock',
        method: 'post',
        timeout: 300,
        response: ({ body }) => {
            const clock = state.settings.clock;
            const { detect, ...changes } = body;
            if (changes.autoTimezone === false && changes.timezone) {
                if (!mockTimezones[changes.timezone]) {
                    return { message: 'Unknown timezone' };
                }
                changes.posix = mockTimezones[changes.timezone];
            }
            Object.assign(clock, changes);
            return clock;
        }
    },
    {
        url: '/openmatrix/state',
        method: 'get',
        response: () => {
            return {
                ...state
            }
        }
    },
    {
        url: '/openmatrix/power',
        method: 'post',
        response: ({ body }) => {
            state.power = body.power;
            return {
                code: 200,
                data: {
                    message: 'OK'
                }
            }
        }
    },
    {
        url: '/openmatrix/autobrightness',
        method: 'post',
        response: ({ body }) => {
            state.autobrightness = body.autobrightness;
            return {
                code: 200,
                data: {
                    message: 'OK'
                }
            }
        }
    },
    {
        url: '/openmatrix/brightness',
        method: 'post',
        response: ({ body }) => {
            state.brightness = body.brightness;
            return {
                code: 200,
                data: {
                    message: 'OK'
                }
            }
        }
    },
    {
        url: '/openmatrix/mode',
        method: 'post',
        timeout: 1000,
        response: ({ body }) => {
            state.mode = body.mode;
            return {
                code: 200,
                data: {
                    message: 'OK'
                }
            }
        }
    },
    {
        url: '/openmatrix/effect',
        method: 'post',
        timeout: 1000,
        response: async ({ body }) => {
            state.effects.selected = body.effect;
            return {
                code: 200,
                data: {
                    message: 'OK'
                }
            }
        }
    },
    {
        url: '/openmatrix/image',
        method: 'get',
        timeout: 1000,
        response: () => {
            return images;
        }
    },
    {
        url: '/openmatrix/image',
        method: 'post',
        timeout: 1000,
        response: async ({ body }) => {
            state.image.selected = body.id;
            return {
                code: 200,
                data: {
                    message: 'OK'
                }
            }
        }  
    },
    {
        url: '/openmatrix/image',
        method: 'patch',
        timeout: 1000,
        response: async (context) => {
            return {
                code: 200,
                data: {
                    message: 'OK'
                }
            }
        }
    },
    {
        url: '/openmatrix/text',
        method: 'post',
        timeout: 1000,
        response: async ({ body }) => {
            state.text.payload = body.payload;
            state.text.size = body.size;

            return {
                code: 200,
                data: {
                    message: 'OK'
                }
            };
        }
    },
    {
        url: '/openmatrix/settings/mqtt',
        method: 'post',
        timeout: 1000,
        response: async ({ body }) => {
            state.settings.mqtt = body;
            return {
                code: 200,
                data: {
                    message: 'OK'
                }
            };
        }
    },
    {
        url: '/openmatrix/settings/edmx',
        method: 'post',
        timeout: 1000,
        response: async ({ body }) => {
            state.settings.edmx = body;
            return {
                code: 200,
                data: {
                    message: 'OK'
                }
            };
        }
    },
    {
        url: '/openmatrix/settings/hass',
        method: 'post',
        timeout: 1000,
        response: async ({ body }) => {
            state.settings.hass = body;
            return {
                code: 200,
                data: {
                    message: 'OK'
                }
            };
        }
    },
    {
        url: '/openmatrix/settings/network/reset',
        method: 'post',
        timeout: 1000,
        response: () => {
            return {
                code: 200,
                data: {
                    message: 'OK'
                }
            };
        }
    },
    {
        url: '/openmatrix/settings/factory/reset',
        method: 'post',
        timeout: 1000,
        response: () => {
            return {
                code: 200,
                data: {
                    message: 'OK'
                }
            };
        }
    }
];