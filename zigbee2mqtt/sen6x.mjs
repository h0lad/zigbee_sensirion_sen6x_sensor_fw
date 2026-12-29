import {Zcl} from 'zigbee-herdsman';
import * as exposes from 'zigbee-herdsman-converters/lib/exposes';
import * as m from 'zigbee-herdsman-converters/lib/modernExtend';
import * as reporting from 'zigbee-herdsman-converters/lib/reporting';

const e = exposes.presets;
const access = exposes.access;

const sensorStates =
    [ 'absent', 'starting', 'ready', 'unsupported', 'error', 'cleaning' ];
const particleStates = [
  'unavailable', 'partial', 'complete', 'fan_warning', 'fault_latched',
  'status_unknown'
];

function writable(name, ID, type) {
  return {name, ID, type, write : true};
}

const sensorCluster = {
  name : 'sen6xSensor',
  ID : 0xfc00,
  attributes : {
    sensorModel : {name : 'sensorModel', ID : 0, type : Zcl.DataType.ENUM8},
    sensorState : {name : 'sensorState', ID : 1, type : Zcl.DataType.ENUM8},
    deviceStatus :
        {name : 'deviceStatus', ID : 2, type : Zcl.DataType.BITMAP32},
    cleanInterval : writable('cleanInterval', 4, Zcl.DataType.UINT8),
    manualClean : {
      name : 'manualClean',
      ID : 3,
      type : Zcl.DataType.BOOLEAN,
      write : true,
      read : false
    },
    sensorIdentity :
        {name : 'sensorIdentity', ID : 5, type : Zcl.DataType.OCTET_STR},
    particleStatus :
        {name : 'particleStatus', ID : 6, type : Zcl.DataType.ENUM8},
    reportInterval : writable('reportInterval', 7, Zcl.DataType.UINT16),
    adaptiveReporting : writable('adaptiveReporting', 8, Zcl.DataType.BOOLEAN),
    reportMaxInterval : writable('reportMaxInterval', 9, Zcl.DataType.UINT16),
    reportLearningPeriod : writable('reportLearningPeriod', 10, Zcl.DataType.UINT16),
    routerStatistics :
        {name : 'routerStatistics', ID : 0x10, type : Zcl.DataType.OCTET_STR},
  },
  commands : {},
  commandsResponse : {},
};

const measurements =
    [
      {
        cluster : 'msTemperatureMeasurement',
        property : 'temperature',
        scale : 0.01,
        invalid : -32768,
        change : 30
      },
      {
        cluster : 'msRelativeHumidity',
        property : 'humidity',
        scale : 0.01,
        invalid : 65535,
        change : 200
      },
      {
        cluster : 'msCO2',
        property : 'co2',
        scale : 1000000,
        change : 0.00005,
        requires : 'co2'
      },
      {
        endpoint : 5,
        property : 'voc_index',
        description : 'Sensirion VOC index',
        requires : 'gas'
      },
      {
        endpoint : 6,
        property : 'nox_index',
        description : 'Sensirion NOx index',
        requires : 'gas'
      },
      {
        endpoint : 7,
        property : 'formaldehyde',
        unit : 'ppb',
        description : 'Formaldehyde concentration',
        requires : 'formaldehyde'
      },
      {
        endpoint : 8,
        property : 'particles_03_05',
        unit : 'particles/cm³',
        decimals : 1,
        description : 'Particles 0.3–0.5 µm',
        change : 0.1,
        requires : 'universal'
      },
      {
        endpoint : 9,
        property : 'particles_05_1',
        unit : 'particles/cm³',
        decimals : 1,
        description : 'Particles 0.5–1 µm',
        change : 0.1,
        requires : 'universal'
      },
      {
        endpoint : 10,
        property : 'particles_1_25',
        unit : 'particles/cm³',
        decimals : 1,
        description : 'Particles 1–2.5 µm',
        change : 0.1,
        requires : 'universal'
      },
      {
        endpoint : 11,
        property : 'particles_25_4',
        unit : 'particles/cm³',
        decimals : 1,
        description : 'Particles 2.5–4 µm',
        change : 0.1,
        requires : 'universal'
      },
      {
        endpoint : 12,
        property : 'particles_4_10',
        unit : 'particles/cm³',
        decimals : 1,
        description : 'Particles 4–10 µm',
        change : 0.1,
        requires : 'universal'
      },
    ].map((field) => field.cluster
                         ? {endpoint : 1, attribute : 'measuredValue', ...field}
                         : {
                             cluster : 'genAnalogInput',
                             attribute : 'presentValue',
                             change : 1,
                             ...field
                           });

const variants = [
  {name : 'SEN62', gas : false, co2 : false, formaldehyde : false},
  {name : 'SEN63C', gas : false, co2 : true, formaldehyde : false},
  {name : 'SEN65', gas : true, co2 : false, formaldehyde : false},
  {name : 'SEN66', gas : true, co2 : true, formaldehyde : false},
  {name : 'SEN68', gas : true, co2 : false, formaldehyde : true},
  {name : 'SEN69C', gas : true, co2 : true, formaldehyde : true},
];

const networkStates = [ 'joining', 'online', 'recovering' ];
const resetReasons = [
  'unknown',
  'power_on',
  'external',
  'software',
  'panic',
  'interrupt_watchdog',
  'task_watchdog',
  'watchdog',
  'deep_sleep',
  'brownout',
  'sdio',
  'usb',
  'jtag',
  'efuse',
  'power_glitch',
  'cpu_lockup',
];

const routerStatistics = [
  {
    property : 'uptime',
    offset : 10,
    type : 'readUInt32LE',
    unit : 's',
    description : 'Time since boot'
  },
  {
    property : 'heap_free',
    offset : 14,
    type : 'readUInt32LE',
    unit : 'B',
    description : 'Available memory'
  },
  {
    property : 'heap_minimum',
    offset : 18,
    type : 'readUInt32LE',
    unit : 'B',
    description : 'Lowest available memory since boot'
  },
  {
    property : 'router_children',
    offset : 5,
    type : 'readUInt8',
    description : 'Directly attached children'
  },
  {
    property : 'router_neighbors',
    offset : 6,
    type : 'readUInt16LE',
    description : 'Entries in the neighbor table'
  },
  {
    property : 'router_routes',
    offset : 8,
    type : 'readUInt16LE',
    description : 'Active routing table entries'
  },
  {
    property : 'relayed_packets',
    offset : 22,
    type : 'readUInt32LE',
    description : 'Unicast packets forwarded since boot'
  },
  {
    property : 'tx_retries',
    offset : 26,
    type : 'readUInt32LE',
    description : 'APS unicast retries since boot'
  },
  {
    property : 'tx_failures',
    offset : 30,
    type : 'readUInt32LE',
    description : 'Failed APS unicasts since boot'
  },
  {
    property : 'route_discoveries',
    offset : 34,
    type : 'readUInt32LE',
    description : 'Route discoveries initiated since boot'
  },
  {
    property : 'buffer_failures',
    offset : 38,
    type : 'readUInt32LE',
    description : 'Packet buffer allocation failures since boot'
  },
  {
    property : 'commissioning_attempts',
    offset : 42,
    type : 'readUInt32LE',
    description : 'Network initialization and join attempts since boot'
  },
  {
    property : 'child_capacity',
    offset : 46,
    type : 'readUInt8',
    description : 'Maximum direct children'
  },
  {
    property : 'last_network_status',
    offset : 47,
    type : 'readUInt8',
    description : 'Most recent Zigbee network status code'
  },
  {
    property : 'zigbee_channel',
    offset : 3,
    type : 'readUInt8',
    description : 'Current Zigbee radio channel'
  },
  {
    property : 'tx_power',
    offset : 4,
    type : 'readInt8',
    unit : 'dBm',
    description : 'Configured radio transmit power'
  },
];

function decodeRouterStatistics(value) {
  if (!Buffer.isBuffer(value) && !Array.isArray(value) &&
      !(value instanceof Uint8Array)) {
    return {};
  }

  const data = Buffer.from(value);
  if (data.length !== 48 || data[0] !== 1) {
    return {};
  }

  const result = {
    network_state : networkStates[data[1]] ?? 'unknown',
    reset_reason : resetReasons[data[2]] ?? 'unknown',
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

function normalize(value, scale = 1, invalid, decimals = 2) {
  if (!Number.isFinite(value) || value === invalid) {
    return null;
  }

  const factor = 10 ** decimals;
  return Math.round(value * scale * factor) / factor;
}

const fanSpeedWarningMask = 1 << 21;
const latchedSensorErrors = [
  [ 12, 'co2_1' ],
  [ 11, 'pm' ],
  [ 10, 'formaldehyde' ],
  [ 9, 'co2_2' ],
  [ 7, 'gas' ],
  [ 6, 'temperature_humidity' ],
  [ 4, 'fan' ],
];

function validInterval(value) {
  return Number.isInteger(value) && value >= 5 && value <= 3600;
}

const adaptiveSettings = [
  {
    key : 'adaptive_reporting',
    attribute : 'adaptiveReporting',
    description : 'Learn measurement noise and report sustained changes'
  },
  {
    key : 'report_max_interval',
    attribute : 'reportMaxInterval',
    min : 300,
    max : 3600,
    unit : 's',
    description : 'Maximum time between measurement reports'
  },
  {
    key : 'report_learning_period',
    attribute : 'reportLearningPeriod',
    min : 5,
    max : 120,
    unit : 'min',
    description : 'Rolling noise estimation window'
  },
];

async function readReporting(endpoint) {
  try {
    const settings = await endpoint.read(
        'sen6xSensor', adaptiveSettings.map(setting => setting.attribute));
    return settings?.adaptiveReporting === undefined ? undefined : settings;
  } catch (error) {
    if (error.code !== Zcl.Status.UNSUPPORTED_ATTRIBUTE) {
      throw error;
    }
  }
}

function decodeStatus({
  sensorModel,
  sensorState,
  deviceStatus,
  cleanInterval,
  sensorIdentity,
  particleStatus,
  reportInterval,
  routerStatistics,
  ...settings
}) {
  const result = decodeRouterStatistics(routerStatistics);
  if (reportInterval !== undefined) {
    result.report_interval =
        validInterval(reportInterval) ? reportInterval : null;
  }

  for (const {key, attribute, min, max, unit} of adaptiveSettings) {
    const value = settings[attribute];
    if (value !== undefined) {
      result[key] =
          unit
              ? (Number.isInteger(value) && value >= min && value <= max ? value
                                                                         : null)
              : ([ 0, 1, false, true ].includes(value) ? Boolean(value) : null);
    }
  }

  if (cleanInterval !== undefined) {
    result.auto_clean_interval = normalize(cleanInterval, 1, 255);
  }

  if (deviceStatus !== undefined) {
    const valid = Number.isInteger(deviceStatus) && deviceStatus >= 0 &&
                  deviceStatus < 0xffffffff;
    const errors =
        latchedSensorErrors.filter(([ bit ]) => deviceStatus & (1 << bit))
            .map(([, name ]) => name);
    result.fan_speed_warning =
        valid ? Boolean(deviceStatus & fanSpeedWarningMask) : null;
    result.sensor_errors = valid ? (errors.join(', ') || 'none') : null;
  }

  const detected = variants[sensorModel];
  if (sensorModel !== undefined) {
    result.sensor_model = detected?.name ?? null;
  }

  if (sensorState !== undefined) {
    result.sensor_status = sensorStates[sensorState] ?? 'error';
    if ([ 'absent', 'unsupported' ].includes(result.sensor_status)) {
      result.sensor_model = null;
    }
  }

  if (sensorIdentity !== undefined ||
      [ 'absent', 'unsupported' ].includes(result.sensor_status)) {
    const data =
        sensorIdentity instanceof Uint8Array || Array.isArray(sensorIdentity)
            ? Buffer.from(sensorIdentity)
            : null;
    const valid = data?.length === 34 &&
                  !['absent', 'unsupported'].includes(result.sensor_status);
    const end = valid ? data.indexOf(0, 2) : -1;
    const serial = end > 2 ? data.toString('latin1', 2, end) : '';
    result.sensor_serial = /^[\x20-\x7e]+$/.test(serial) ? serial : null;
    result.sensor_firmware = valid && data.readUInt16BE() !== 0xffff
                                 ? `${data[0]}.${data[1]}`
                                 : null;
  }

  const unavailable =
      sensorState !== undefined && result.sensor_status !== 'ready';
  if (unavailable || particleStatus !== undefined) {
    result.particle_status =
        unavailable ? 'unavailable' : (particleStates[particleStatus] ?? null);
  }

  if (deviceStatus === undefined &&
      [ 'absent', 'unsupported', 'starting', 'cleaning' ].includes(
          result.sensor_status)) {
    result.fan_speed_warning = null;
    result.sensor_errors = null;
  }

  for (const field of measurements) {
    if (unavailable ||
        (sensorModel !== undefined && field.requires &&
         field.requires !== 'universal' && !detected?.[field.requires])) {
      result[field.property] = null;
    }
  }

  return result;
}

function measurementExpose({property, description, unit}) {
  if (!description) {
    return e[property]().withAccess(access.STATE_GET);
  }

  const expose =
      e.numeric(property, access.STATE_GET).withDescription(description);
  return unit ? expose.withUnit(unit) : expose;
}

function createDefinition(variant) {
  const fields = measurements.filter((field) => !field.requires ||
                                                variant[field.requires]);
  const properties = new Map(fields.map((field) => [field.property, field]));
  const sensors = fields.map(measurementExpose);
  const controls = [];

  function configureMeasurement(target, field, seconds, managed) {
    return target.configureReporting(
        field.cluster, [ {
          attribute : field.attribute,
          minimumReportInterval : managed ? 0 : seconds,
          maximumReportInterval : managed ? 0xffff : Math.max(300, seconds * 2),
          reportableChange : field.change,
        } ]);
  }

  const clusters = new Set(fields.map((field) => field.cluster));
  const fromZigbee = [...clusters ].map(
      (cluster) => ({
        cluster,
        type : [ 'attributeReport', 'readResponse' ],
        convert : (model, message) => {
          const field =
              fields.find((item) => item.cluster === cluster &&
                                    item.endpoint === message.endpoint.ID);
          if (field && message.data[field.attribute] !== undefined) {
            return {
              [field.property] : normalize(message.data[field.attribute],
                                           field.scale, field.invalid,
                                           field.decimals)
            };
          }
        },
      }));

  if (variant.universal) {
    fromZigbee.push({
      cluster : 'sen6xSensor',
      type : [ 'attributeReport', 'readResponse' ],
      convert : (model, message) => decodeStatus(message.data),
    });

    sensors.push(
        e.numeric('report_interval', access.ALL)
            .withCategory('config')
            .withUnit('s')
            .withValueMin(5)
            .withValueMax(3600)
            .withValueStep(1)
            .withDescription(
                'Minimum interval for routine measurement updates. Faults can report sooner.'));
    controls.push({
      key : [ 'report_interval' ],
      convertGet : async (entity, key, meta) => {
        await meta.device.getEndpoint(1).read('sen6xSensor',
                                              [ 'reportInterval' ]);
      },
      convertSet : async (entity, key, value, meta) => {
        if (!validInterval(value)) {
          throw new Error('Report interval must be 5–3600 whole seconds');
        }

        const endpoint = meta.device.getEndpoint(1);
        const managed = await readReporting(endpoint);
        if (managed && value > managed.reportMaxInterval) {
          throw new Error('Minimum interval exceeds report_max_interval');
        }
        await endpoint.write('sen6xSensor', {reportInterval : value});
        const actual = await endpoint.read('sen6xSensor', [ 'reportInterval' ]);
        if (actual.reportInterval !== value) {
          throw new Error('Device did not confirm the requested interval');
        }

        if (managed) {
          return;
        }

        for (const field of fields) {
          const target = meta.device.getEndpoint(field.endpoint);
          if (target) {
            await configureMeasurement(target, field, value);
          }
        }
      },
    });

    for (const {key, attribute, min, max, unit, description} of
             adaptiveSettings) {
      const control = unit ? e.numeric(key, access.ALL)
                                 .withUnit(unit)
                                 .withValueMin(min)
                                 .withValueMax(max)
                                 .withValueStep(1)
                           : e.binary(key, access.ALL, true, false);
      sensors.push(control.withCategory('config').withDescription(description));
      controls.push({
        key : [ key ],
        convertGet : async (entity, key, meta) => {
          await meta.device.getEndpoint(1).read('sen6xSensor', [ attribute ]);
        },
        convertSet : async (entity, key, value, meta) => {
          const endpoint = meta.device.getEndpoint(1);
          if (unit ? !Number.isInteger(value) || value < min || value > max
                   : typeof value !== 'boolean') {
            throw new Error('Invalid ' + key);
          }
          if (key === 'report_max_interval') {
            const current =
                await endpoint.read('sen6xSensor', [ 'reportInterval' ]);
            if (value < current.reportInterval) {
              throw new Error('Maximum interval is below report_interval');
            }
          }

          await endpoint.write('sen6xSensor', {[attribute] : Number(value)});
          const actual = await endpoint.read('sen6xSensor', [ attribute ]);
          if (decodeStatus(actual)[key] !== value) {
            throw new Error('Device did not confirm ' + key);
          }
          return {state : {[key] : value}};
        }
      });
    }

    sensors.push(
        e.numeric('auto_clean_interval', access.ALL)
            .withCategory('config')
            .withUnit('d')
            .withValueMin(0)
            .withValueMax(254)
            .withValueStep(1)
            .withDescription(
                'Days of continuous measurement between fan cleaning cycles. Zero disables cleaning.'));
    controls.push({
      key : [ 'auto_clean_interval' ],
      convertGet : async (entity, key, meta) => {
        await meta.device.getEndpoint(1).read('sen6xSensor',
                                              [ 'cleanInterval' ]);
      },
      convertSet : async (entity, key, value, meta) => {
        if (!Number.isInteger(value) || value < 0 || value > 254) {
          throw new Error('Cleaning interval must be 0–254 whole days');
        }

        const endpoint = meta.device.getEndpoint(1);
        await endpoint.write('sen6xSensor', {cleanInterval : value});
        await endpoint.read('sen6xSensor', [ 'cleanInterval' ]);
      },
    });

    sensors.push(
        e.enum('manual_clean', access.SET, [ 'START' ])
            .withCategory('config')
            .withDescription(
                'Start a 10-second fan cleaning cycle while the sensor is ready'));
    controls.push({
      key : [ 'manual_clean' ],
      convertSet : async (entity, key, value, meta) => {
        if (value !== 'START' || meta.state.sensor_status !== 'ready') {
          throw new Error('Fan cleaning requires START and a ready sensor');
        }

        await meta.device.getEndpoint(1).write('sen6xSensor',
                                               {manualClean : 1});
      },
    });

    sensors.push(e.text('sensor_model', access.STATE_GET)
                     .withDescription('Detected sensor model'));
    sensors.push(
        e.enum('sensor_status', access.STATE_GET, sensorStates)
            .withDescription('Sensor connection and acquisition status'));
    properties.set(
        'sensor_model',
        {endpoint : 1, cluster : 'sen6xSensor', attribute : 'sensorModel'});
    properties.set(
        'sensor_status',
        {endpoint : 1, cluster : 'sen6xSensor', attribute : 'sensorState'});

    for (const [property, description] of [
             [ 'sensor_serial', 'SEN6x serial number' ],
             [ 'sensor_firmware', 'SEN6x firmware version' ]]) {
      sensors.push(e.text(property, access.STATE_GET)
                       .withCategory('diagnostic')
                       .withDescription(description));
      properties.set(property, {
        endpoint : 1,
        cluster : 'sen6xSensor',
        attribute : 'sensorIdentity'
      });
    }

    sensors.push(
        e.enum('particle_status', access.STATE_GET, particleStates)
            .withCategory('diagnostic')
            .withDescription(
                'Particle band availability and SEN6x fan or PM warnings'));
    properties.set(
        'particle_status',
        {endpoint : 1, cluster : 'sen6xSensor', attribute : 'particleStatus'});

    sensors.push(
        e.binary('fan_speed_warning', access.STATE_GET, true, false)
            .withCategory('diagnostic')
            .withDescription(
                'Fan speed outside tolerance. Particle readings may be unreliable.'));
    sensors.push(
        e.text('sensor_errors', access.STATE_GET)
            .withCategory('diagnostic')
            .withDescription('Latched SEN6x errors since reset or last clear'));
    for (const property of ['fan_speed_warning', 'sensor_errors']) {
      properties.set(
          property,
          {endpoint : 1, cluster : 'sen6xSensor', attribute : 'deviceStatus'});
    }

    for (const statistic of routerStatistics) {
      const expose = e.numeric(statistic.property, access.STATE_GET)
                         .withDescription(statistic.description)
                         .withCategory('diagnostic');
      if (statistic.unit) {
        expose.withUnit(statistic.unit);
      }

      sensors.push(expose);
    }

    sensors.push(e.enum('network_state', access.STATE_GET, [
                    ...networkStates, 'unknown'
                  ]).withCategory('diagnostic'));
    sensors.push(e.enum('reset_reason', access.STATE_GET, resetReasons)
                     .withCategory('diagnostic'));
    for (const property
             of [...routerStatistics.map((statistic) => statistic.property),
                 'network_state', 'reset_reason']) {
      properties.set(property, {
        endpoint : 1,
        cluster : 'sen6xSensor',
        attribute : 'routerStatistics'
      });
    }
  }

  return {
    zigbeeModel : [ `${variant.name}-Router` ],
    model : `${variant.name}-Router`,
    vendor : 'DIY-SEN6',
    description : `${variant.name} air quality sensor and Zigbee router`,
    ota : variant.universal
              ? {manufacturerName : 'DIY-SEN6', modelId : 'SEN6x-Router'}
              : undefined,
    extend : variant.universal
                 ? [ m.deviceAddCustomCluster('sen6xSensor', sensorCluster) ]
                 : [],
    fromZigbee,
    toZigbee : [
      {
        key : [...properties.keys() ],
        convertGet : async (entity, key, meta) => {
          const sensor = properties.get(key);
          await meta.device.getEndpoint(sensor.endpoint).read(sensor.cluster, [
            sensor.attribute
          ]);
        },
      },
      ...controls
    ],
    exposes : sensors,
    configure : async (device, coordinatorEndpoint) => {
      const endpoint = device.getEndpoint(1);
      let seconds = 30;
      let managed;

      if (variant.universal) {
        device.addCustomCluster('sen6xSensor', sensorCluster);
        await reporting.bind(endpoint, coordinatorEndpoint, [ 'sen6xSensor' ]);

        managed = await readReporting(endpoint);
        const statusReporting = [
          'sensorModel', 'sensorState', 'deviceStatus', 'particleStatus'
        ].map((attribute) => ({
                attribute,
                minimumReportInterval : 0,
                maximumReportInterval : managed ? 3600 : 60,
              }));
        statusReporting.push({
          attribute : 'sensorIdentity',
          minimumReportInterval : 0,
          maximumReportInterval : 3600
        });
        statusReporting.push({
          attribute : 'routerStatistics',
          minimumReportInterval : managed ? 1800 : 30,
          maximumReportInterval : managed ? 3600 : 300
        });
        await endpoint.configureReporting('sen6xSensor', statusReporting);

        const settings = await endpoint.read('sen6xSensor', [
          'sensorModel', 'sensorState', 'deviceStatus', 'particleStatus',
          'cleanInterval', 'reportInterval'
        ]);
        if (validInterval(settings?.reportInterval)) {
          seconds = settings.reportInterval;
        }

        await endpoint.read('sen6xSensor', [ 'sensorIdentity' ]);
        await endpoint.read('sen6xSensor', [ 'routerStatistics' ]);
      }

      for (const field of fields) {
        const target = device.getEndpoint(field.endpoint);
        const missingOptionalEndpoint =
            !target && field.requires === 'universal';
        if (missingOptionalEndpoint) {
          continue;
        }

        await reporting.bind(target, coordinatorEndpoint, [ field.cluster ]);
        await configureMeasurement(target, field, seconds, managed);
        await target.read(field.cluster, [ field.attribute ]);
      }

      device.powerSource = 'DC Source';
      await device.save();
    },
  };
}

export default [
  ...variants.map(createDefinition),
  createDefinition({
    name : 'SEN6x',
    gas : true,
    co2 : true,
    formaldehyde : true,
    universal : true
  }),
];
