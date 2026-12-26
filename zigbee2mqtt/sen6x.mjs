import * as exposes from 'zigbee-herdsman-converters/lib/exposes';
import * as reporting from 'zigbee-herdsman-converters/lib/reporting';
import * as m from 'zigbee-herdsman-converters/lib/modernExtend';
import {Zcl} from 'zigbee-herdsman';

const e = exposes.presets;
const access = exposes.access;
const sensorStates = ['absent', 'starting', 'ready', 'unsupported', 'error'];
const sensorCluster = {
    name: 'sen6xSensor',
    ID: 0xfc00,
    attributes: {
        sensorModel: {name: 'sensorModel', ID: 0, type: Zcl.DataType.ENUM8},
        sensorState: {name: 'sensorState', ID: 1, type: Zcl.DataType.ENUM8},
        routerStatistics: {name: 'routerStatistics', ID: 0x10, type: Zcl.DataType.OCTET_STR},
    },
    commands: {},
    commandsResponse: {},
};

const measurements = [
    {cluster: 'msTemperatureMeasurement', property: 'temperature', scale: 0.01, invalid: -32768, change: 50},
    {cluster: 'msRelativeHumidity', property: 'humidity', scale: 0.01, invalid: 65535, change: 100},
    {cluster: 'pm25Measurement', property: 'pm25', scale: 1, change: 1},
    {cluster: 'msCO2', property: 'co2', scale: 1000000, change: 0.00005},
];

const analogSensors = [
    {endpoint: 2, property: 'pm1', unit: 'µg/m³', description: 'PM1.0 mass concentration'},
    {endpoint: 3, property: 'pm4', unit: 'µg/m³', description: 'PM4.0 mass concentration'},
    {endpoint: 4, property: 'pm10', unit: 'µg/m³', description: 'PM10.0 mass concentration'},
    {endpoint: 5, property: 'voc_index', description: 'Sensirion VOC index'},
    {endpoint: 6, property: 'nox_index', description: 'Sensirion NOx index'},
    {endpoint: 7, property: 'formaldehyde', unit: 'ppb', description: 'Formaldehyde concentration'},
];

const variants = [
    {name: 'SEN62', gas: false, co2: false, formaldehyde: false},
    {name: 'SEN63C', gas: false, co2: true, formaldehyde: false},
    {name: 'SEN65', gas: true, co2: false, formaldehyde: false},
    {name: 'SEN66', gas: true, co2: true, formaldehyde: false},
    {name: 'SEN68', gas: true, co2: false, formaldehyde: true},
    {name: 'SEN69C', gas: true, co2: true, formaldehyde: true},
];

const networkStates = ['joining', 'online', 'recovering'];
const resetReasons = [
    'unknown', 'power_on', 'external', 'software', 'panic', 'interrupt_watchdog', 'task_watchdog', 'watchdog',
    'deep_sleep', 'brownout', 'sdio', 'usb', 'jtag', 'efuse', 'power_glitch', 'cpu_lockup',
];
const routerStatistics = [
    {property: 'uptime', offset: 10, type: 'readUInt32LE', unit: 's', description: 'Time since boot'},
    {property: 'heap_free', offset: 14, type: 'readUInt32LE', unit: 'B', description: 'Available memory'},
    {property: 'heap_minimum', offset: 18, type: 'readUInt32LE', unit: 'B', description: 'Lowest available memory since boot'},
    {property: 'router_children', offset: 5, type: 'readUInt8', description: 'Directly attached children'},
    {property: 'router_neighbors', offset: 6, type: 'readUInt16LE', description: 'Entries in the neighbor table'},
    {property: 'router_routes', offset: 8, type: 'readUInt16LE', description: 'Active routing table entries'},
    {property: 'relayed_packets', offset: 22, type: 'readUInt32LE', description: 'Unicast packets forwarded since boot'},
    {property: 'tx_retries', offset: 26, type: 'readUInt32LE', description: 'APS unicast retries since boot'},
    {property: 'tx_failures', offset: 30, type: 'readUInt32LE', description: 'Failed APS unicasts since boot'},
    {property: 'route_discoveries', offset: 34, type: 'readUInt32LE', description: 'Route discoveries initiated since boot'},
    {property: 'buffer_failures', offset: 38, type: 'readUInt32LE', description: 'Packet buffer allocation failures since boot'},
    {property: 'commissioning_attempts', offset: 42, type: 'readUInt32LE', description: 'Network initialization and join attempts since boot'},
    {property: 'child_capacity', offset: 46, type: 'readUInt8', description: 'Maximum direct children'},
    {property: 'last_network_status', offset: 47, type: 'readUInt8', description: 'Most recent Zigbee network status code'},
    {property: 'zigbee_channel', offset: 3, type: 'readUInt8', description: 'Current Zigbee radio channel'},
    {property: 'tx_power', offset: 4, type: 'readInt8', unit: 'dBm', description: 'Configured radio transmit power'},
];

function decodeRouterStatistics(value) {
    if (!Buffer.isBuffer(value) && !Array.isArray(value) && !(value instanceof Uint8Array)) {
        return {};
    }
    const data = Buffer.from(value);
    if (data.length !== 48 || data[0] !== 1) {
        return {};
    }
    const result = {
        network_state: networkStates[data[1]] ?? 'unknown',
        reset_reason: resetReasons[data[2]] ?? 'unknown',
    };
    for (const statistic of routerStatistics) {
        result[statistic.property] = data[statistic.type](statistic.offset);
    }
    if (result.zigbee_channel < 11 || result.zigbee_channel > 26) {
        result.zigbee_channel = null;
    }
    if (result.last_network_status === 255) {
        result.last_network_status = null;
    }
    return result;
}

function normalize(value, scale = 1, invalid) {
    if (!Number.isFinite(value) || value === invalid) {
        return null;
    }
    return Math.round(value * scale * 100) / 100;
}

function analogSupported(sensor, variant) {
    if (sensor.endpoint === 5 || sensor.endpoint === 6) {
        return variant.gas;
    }
    return sensor.endpoint !== 7 || variant.formaldehyde;
}

function createDefinition(variant) {
    const standard = measurements.filter((sensor) => sensor.property !== 'co2' || variant.co2);
    const analog = analogSensors.filter((sensor) => analogSupported(sensor, variant));
    const properties = new Map([
        ...standard.map((sensor) => [sensor.property, {endpoint: 1, cluster: sensor.cluster, attribute: 'measuredValue'}]),
        ...analog.map((sensor) => [sensor.property, {endpoint: sensor.endpoint, cluster: 'genAnalogInput', attribute: 'presentValue'}]),
    ]);

    const sensors = [e.temperature(), e.humidity(), e.pm25()];
    if (variant.co2) {
        sensors.push(e.co2());
    }
    for (const sensor of analog) {
        const expose = e.numeric(sensor.property, access.STATE_GET).withDescription(sensor.description);
        if (sensor.unit) {
            expose.withUnit(sensor.unit);
        }
        sensors.push(expose);
    }
    for (const sensor of sensors) {
        sensor.withAccess(access.STATE_GET);
    }
    if (variant.universal) {
        sensors.push(e.text('sensor_model', access.STATE_GET).withDescription('Detected sensor model'));
        sensors.push(e.enum('sensor_status', access.STATE_GET, sensorStates).withDescription('Sensor connection and acquisition status'));
        properties.set('sensor_model', {endpoint: 1, cluster: 'sen6xSensor', attribute: 'sensorModel'});
        properties.set('sensor_status', {endpoint: 1, cluster: 'sen6xSensor', attribute: 'sensorState'});
        for (const statistic of routerStatistics) {
            const expose = e.numeric(statistic.property, access.STATE_GET).withDescription(statistic.description).withCategory('diagnostic');
            if (statistic.unit) {
                expose.withUnit(statistic.unit);
            }
            sensors.push(expose);
        }
        sensors.push(e.enum('network_state', access.STATE_GET, [...networkStates, 'unknown']).withCategory('diagnostic'));
        sensors.push(e.enum('reset_reason', access.STATE_GET, resetReasons).withCategory('diagnostic'));
        for (const property of [...routerStatistics.map((statistic) => statistic.property), 'network_state', 'reset_reason']) {
            properties.set(property, {endpoint: 1, cluster: 'sen6xSensor', attribute: 'routerStatistics'});
        }
    }

    return {
        zigbeeModel: [`${variant.name}-Router`],
        model: `${variant.name}-Router`,
        vendor: 'DIY-SEN6',
        description: `${variant.name} air quality sensor and Zigbee router`,
        ota: variant.universal ? {manufacturerName: 'DIY-SEN6', modelId: 'SEN6x-Router'} : undefined,
        extend: variant.universal ? [m.deviceAddCustomCluster('sen6xSensor', sensorCluster)] : [],
        fromZigbee: [
            ...(variant.universal ? [{
                cluster: 'sen6xSensor',
                type: ['attributeReport', 'readResponse'],
                convert: (model, message) => {
                    const result = {};
                    if (message.data.sensorModel !== undefined) {
                        result.sensor_model = variants[message.data.sensorModel]?.name ?? null;
                    }
                    if (message.data.sensorState !== undefined) {
                        result.sensor_status = sensorStates[message.data.sensorState] ?? 'error';
                        if (result.sensor_status !== 'ready') {
                            for (const sensor of [...standard, ...analog]) {
                                result[sensor.property] = null;
                            }
                        }
                    }
                    if (message.data.routerStatistics !== undefined) {
                        Object.assign(result, decodeRouterStatistics(message.data.routerStatistics));
                    }
                    return result;
                },
            }] : []),
            ...standard.map((sensor) => ({
                cluster: sensor.cluster,
                type: ['attributeReport', 'readResponse'],
                convert: (model, message) => {
                    if (message.data.measuredValue !== undefined) {
                        return {[sensor.property]: normalize(message.data.measuredValue, sensor.scale, sensor.invalid)};
                    }
                },
            })),
            {
                cluster: 'genAnalogInput',
                type: ['attributeReport', 'readResponse'],
                convert: (model, message) => {
                    const sensor = analog.find((entry) => entry.endpoint === message.endpoint.ID);
                    if (sensor && message.data.presentValue !== undefined) {
                        return {[sensor.property]: normalize(message.data.presentValue)};
                    }
                },
            },
        ],
        toZigbee: [{
            key: [...properties.keys()],
            convertGet: async (entity, key, meta) => {
                const sensor = properties.get(key);
                await meta.device.getEndpoint(sensor.endpoint).read(sensor.cluster, [sensor.attribute]);
            },
        }],
        exposes: sensors,
        configure: async (device, coordinatorEndpoint) => {
            const endpoint = device.getEndpoint(1);
            if (variant.universal) {
                device.addCustomCluster('sen6xSensor', sensorCluster);
                await reporting.bind(endpoint, coordinatorEndpoint, ['sen6xSensor']);
                const statusReporting = ['sensorModel', 'sensorState'].map((attribute) => ({
                    attribute,
                    minimumReportInterval: 0,
                    maximumReportInterval: 60,
                }));
                statusReporting.push({attribute: 'routerStatistics', minimumReportInterval: 30, maximumReportInterval: 300});
                await endpoint.configureReporting('sen6xSensor', statusReporting);
                await endpoint.read('sen6xSensor', ['sensorModel', 'sensorState', 'routerStatistics']);
            }
            await reporting.bind(endpoint, coordinatorEndpoint, standard.map((sensor) => sensor.cluster));
            for (const sensor of standard) {
                await endpoint.configureReporting(sensor.cluster, [{
                    attribute: 'measuredValue',
                    minimumReportInterval: 30,
                    maximumReportInterval: 300,
                    reportableChange: sensor.change,
                }]);
                await endpoint.read(sensor.cluster, ['measuredValue']);
            }
            for (const sensor of analog) {
                const analogEndpoint = device.getEndpoint(sensor.endpoint);
                await reporting.bind(analogEndpoint, coordinatorEndpoint, ['genAnalogInput']);
                await analogEndpoint.configureReporting('genAnalogInput', [{
                    attribute: 'presentValue',
                    minimumReportInterval: 30,
                    maximumReportInterval: 300,
                    reportableChange: 1,
                }]);
                await analogEndpoint.read('genAnalogInput', ['presentValue']);
            }
            device.powerSource = 'DC Source';
            await device.save();
        },
    };
}

export default [
    ...variants.map(createDefinition),
    createDefinition({name: 'SEN6x', gas: true, co2: true, formaldehyde: true, universal: true}),
];
