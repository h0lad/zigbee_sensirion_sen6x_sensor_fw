import assert from 'node:assert/strict';
import {createRequire} from 'node:module';
import test from 'node:test';
import {pathToFileURL} from 'node:url';

const converterUrl = process.env.SEN6X_CONVERTER_PATH
                         ? pathToFileURL(process.env.SEN6X_CONVERTER_PATH)
                         : new URL('../zigbee2mqtt/sen6x.mjs', import.meta.url);
const {default : definitions} = await import(converterUrl);
const require = createRequire(converterUrl);
const {prepareDefinition} = require('zigbee-herdsman-converters');
const {Zcl} = require('zigbee-herdsman');

function exposesFor(definition, device) {
  return typeof definition.exposes === 'function'
             ? definition.exposes(device) : definition.exposes;
}

test('Zigbee2MQTT accepts every external definition', () => {
  for (const definition of definitions) {
    const prepared =
        prepareDefinition({...definition, externalConverterName : 'sen6x.mjs'});
    assert.equal(prepared.model, definition.model);
    assert.equal(exposesFor(prepared).length, exposesFor(definition).length);
    assert.deepEqual(
        prepared.ota,
        definition.model === 'SEN6x-Router'
            ? {manufacturerName : 'DIY-SEN6', modelId : 'SEN6x-Router'}
            : undefined);
  }
});

test('particle headings show diameter ranges without changing MQTT keys', () => {
  const definition = definitions.find(d => d.model === 'SEN6x-Router');
  const prepared =
      prepareDefinition({...definition, externalConverterName : 'sen6x.mjs'});
  const bands = exposesFor(prepared).filter(e => e.property?.startsWith('particles_'));
  assert.deepEqual(bands.map(e => [e.property, e.label]), [
    ['particles_03_05', 'Particles 0.3–0.5 µm'],
    ['particles_05_1', 'Particles 0.5–1 µm'],
    ['particles_1_25', 'Particles 1–2.5 µm'],
    ['particles_25_4', 'Particles 2.5–4 µm'],
    ['particles_4_10', 'Particles 4–10 µm'],
  ]);
  for (const band of bands) {
    assert.equal(band.unit, 'particles/cm³');
    assert.equal(band.description, undefined);
  }
});

function receive(definition, cluster, value, endpoint = 1) {
  const converter =
      definition.fromZigbee.find((entry) => entry.cluster === cluster);
  return converter.convert(definition,
                           {data : value, endpoint : {ID : endpoint}});
}

test('all sensor variants expose their available measurements', () => {
  const properties = {
    SEN62 : [ 'temperature', 'humidity' ],
    SEN63C : [ 'temperature', 'humidity', 'co2' ],
    SEN65 : [ 'temperature', 'humidity', 'voc_index', 'nox_index' ],
    SEN66 : [ 'temperature', 'humidity', 'co2', 'voc_index', 'nox_index' ],
    SEN68 :
        [ 'temperature', 'humidity', 'voc_index', 'nox_index', 'formaldehyde' ],
    SEN69C : [
      'temperature', 'humidity', 'co2', 'voc_index', 'nox_index', 'formaldehyde'
    ],
    SEN6x : [
      'temperature', 'humidity', 'co2', 'voc_index', 'nox_index',
      'formaldehyde', 'particles_03_05', 'particles_05_1', 'particles_1_25',
      'particles_25_4', 'particles_4_10', 'report_interval',
      'adaptive_reporting', 'report_max_interval',
      'auto_clean_interval', 'manual_clean', 'sensor_model', 'sensor_status'
    ],
  };

  assert.equal(definitions.length, 7);

  for (const definition of definitions) {
    assert.deepEqual(definition.zigbeeModel, [ definition.model ]);
    assert.deepEqual(
        exposesFor(definition).filter((entry) => entry.category !== 'diagnostic')
            .map((entry) => entry.property),
        properties[definition.model.replace('-Router', '')]);
  }
});

test(
    'ZCL values are converted to physical units and invalid values clear stale state',
    () => {
      const definition =
          definitions.find((entry) => entry.model === 'SEN69C-Router');
      assert.deepEqual(receive(definition, 'msTemperatureMeasurement',
                               {measuredValue : -525}),
                       {temperature : -5.25});
      assert.deepEqual(
          receive(definition, 'msRelativeHumidity', {measuredValue : 4567}),
          {humidity : 45.67});
      assert.deepEqual(receive(definition, 'msCO2', {measuredValue : 0.001234}),
                       {co2 : 1234});
      assert.deepEqual(
          receive(definition, 'genAnalogInput', {presentValue : 123.4}, 5),
          {voc_index : 123.4});
      assert.deepEqual(
          receive(definition, 'genAnalogInput', {presentValue : 9.9}, 7),
          {formaldehyde : 9.9});
      assert.deepEqual(receive(definition, 'msTemperatureMeasurement',
                               {measuredValue : -32768}),
                       {temperature : null});
      assert.deepEqual(
          receive(definition, 'msRelativeHumidity', {measuredValue : 65535}),
          {humidity : null});
      assert.deepEqual(receive(definition, 'msCO2', {measuredValue : NaN}),
                       {co2 : null});
      assert.deepEqual(
          receive(definition, 'genAnalogInput', {presentValue : NaN}, 6),
          {nox_index : null});
      assert.equal(
          receive(definition, 'genAnalogInput', {presentValue : 12}, 99),
          undefined);
      assert.equal(receive(definition, 'msCO2', {}), undefined);
    });

test('particle size bands use distinct endpoints and preserve zero counts',
     () => {
       const definition =
           definitions.find((entry) => entry.model === 'SEN6x-Router');
       const bands = [
         'particles_03_05', 'particles_05_1', 'particles_1_25',
         'particles_25_4', 'particles_4_10'
       ];
       bands.forEach((property, i) => {
         for (const [value, expected] of [
                  [0, 0], [Math.fround(0.1), 0.1], [Math.fround(23.4), 23.4],
                  [Math.fround(12.34), 12.3], [Math.fround(0.19), 0.2], [NaN, null]
                ]) {
           assert.deepEqual(receive(definition, 'genAnalogInput',
                                    {presentValue : value}, 8 + i),
                            {[property] : expected});
         }
       });
     });

test(
    'configure binds every supported cluster and requests correctly scaled reporting',
    async () => {
      for (const definition of definitions) {
        const bindings = [];
        const reports = [];
        const reads = [];
        const coordinator = {ID : 1};
        let saved = false;
        const customClusters = {};
        const device = {
          addCustomCluster :
              (name, cluster) => { customClusters[name] = cluster; },
          getEndpoint : (id) => ({
            ID : id,
            bind : async (cluster, target) => {
              assert.equal(target, coordinator);
              bindings.push({id, cluster});
            },
            configureReporting : async (cluster, config) => {
              const descriptor =
                  Zcl.Utils.getCluster(cluster, undefined, customClusters);
              for (const item of config) {
                assert.ok(descriptor.attributes[item.attribute]);
              }

              reports.push({id, cluster, config});
            },
            read : async (cluster, attributes) =>
                reads.push({id, cluster, attributes}),
          }),
          save : async () => { saved = true; },
        };

        await definition.configure(device, coordinator);
        if (definition.model === 'SEN6x-Router') {
          const {attributes} =
              Zcl.Utils.getCluster('sen6xSensor', undefined, customClusters);
          for (const [name, value] of Object.entries({
                 manualClean : 1, cleanInterval : 7, reportInterval : 30,
                 adaptiveReporting : 1, reportMaxInterval : 1800
               })) {
            assert.equal(Zcl.Utils.processAttributeWrite(attributes[name], value),
                         value);
          }
          assert.throws(() => Zcl.Utils.processAttributeWrite(
                            attributes.sensorState, 1), /not writable/);
          assert.throws(() => Zcl.Utils.processAttributeWrite(
                            attributes.reportLearningPeriod, 1440), /not writable/);
        }
        assert.equal(saved, true);
        assert.ok(
            bindings.every(({id, cluster}) => cluster !== 'pm25Measurement' &&
                                              ![2, 3, 4].includes(id)));
        assert.equal(device.powerSource, 'DC Source');

        const universal = definition.model === 'SEN6x-Router';
        assert.equal(bindings.length,
                     universal ? 12 : exposesFor(definition).length);
        assert.equal(
            reports.reduce((count, report) => count + report.config.length, 0),
            universal ? 16 : exposesFor(definition).length);

        for (const report of reports) {
          if (report.cluster === 'sen6xSensor') {
            assert.equal(report.config[0].minimumReportInterval, 0);
            assert.equal(report.config[0].maximumReportInterval, 60);

            continue;
          }

          assert.equal(report.config[0].minimumReportInterval, 30);
          assert.equal(report.config[0].maximumReportInterval, 300);
          if (report.cluster === 'msTemperatureMeasurement') {
            assert.equal(report.config[0].reportableChange, 30);
          } else if (report.cluster === 'msRelativeHumidity') {
            assert.equal(report.config[0].reportableChange, 200);
          } else if (report.cluster === 'msCO2') {
            assert.equal(report.config[0].reportableChange, 0.00005);
          }
        }

        for (const converter of definition.toZigbee.filter(
                 (entry) => entry.convertGet)) {
          for (const property of converter.key) {
            await converter.convertGet(null, property, {device});
          }
        }

        assert.equal(reads.length, universal ? exposesFor(definition).length + 13
                                             : exposesFor(definition).length * 2);
      }
    });

test(
    'sensor absence, warm-up, unsupported hardware and errors clear all measurements',
    () => {
      const definition =
          definitions.find((entry) => entry.model === 'SEN6x-Router');
      const measurementProperties =
          exposesFor(definition).filter((entry) => !entry.category)
              .map((entry) => entry.property)
              .filter((property) => !property.startsWith('sensor_'));
      const models = [ 'SEN62', 'SEN63C', 'SEN65', 'SEN66', 'SEN68', 'SEN69C' ];
      for (let model = 0; model < models.length; model++) {
        assert.equal(receive(definition, 'sen6xSensor', {
                       sensorModel : model
                     }).sensor_model,
                     models[model]);
      }

      assert.equal(
          receive(definition, 'sen6xSensor', {sensorModel : 255}).sensor_model,
          null);
      assert.deepEqual(receive(definition, 'sen6xSensor', {sensorState : 2}),
                       {sensor_status : 'ready'});

      for (const state of [0, 1, 3, 4, 5, 99]) {
        const result =
            receive(definition, 'sen6xSensor', {sensorState : state});
        assert.equal(result.sensor_status, [
          'absent', 'starting', 'ready', 'unsupported', 'error', 'cleaning'
        ][state] ?? 'error');

        for (const property of measurementProperties) {
          assert.equal(result[property], null);
        }
      }
    });

test(
    'model changes clear unsupported measurements even if separate reports are lost',
    () => {
      const definition =
          definitions.find((entry) => entry.model === 'SEN6x-Router');
      const report = (data) => receive(definition, 'sen6xSensor', data);
      assert.deepEqual(report({sensorModel : 0}), {
        sensor_model : 'SEN62',
        co2 : null,
        formaldehyde : null,
        voc_index : null,
        nox_index : null,
      });
      assert.deepEqual(report({sensorModel : 3}),
                       {sensor_model : 'SEN66', formaldehyde : null});
      assert.deepEqual(report({sensorModel : 4}),
                       {sensor_model : 'SEN68', co2 : null});
      assert.equal(report({sensorState : 0}).sensor_model, null);
      assert.equal(report({sensorState : 3}).sensor_model, null);
    });

test(
    'report interval validates, verifies and configures all measurement endpoints',
    async () => {
      const definition = definitions.at(-1);
      const control = definition.toZigbee.find(
          (entry) => entry.key.includes('report_interval'));
      const reports = [];
      let actual;
      const device = {
        getEndpoint : (id) => ({
          write : async (cluster, data) => {
            assert.equal(id, 1);
            assert.equal(cluster, 'sen6xSensor');
            actual = data.reportInterval;
          },
          read : async () => ({reportInterval : actual}),
          configureReporting : async (cluster, [ config ]) =>
              reports.push(config),
        })
      };
      const set = (value) =>
          control.convertSet(null, 'report_interval', value, {device});

      for (const invalid of [4, 3601, 5.5, '30', null]) {
        await assert.rejects(set(invalid));
      }

      assert.equal(actual, undefined);

      const unconfirmed = {
        getEndpoint : () => ({
          write : async () => {},
          read : async () => ({reportInterval : 30})
        })
      };
      await assert.rejects(control.convertSet(null, 'report_interval', 60,
                                              {device : unconfirmed}),
                           /did not confirm/);

      for (const seconds of [5, 3600]) {
        reports.length = 0;
        await set(seconds);
        assert.equal(receive(definition, 'sen6xSensor', {
                       reportInterval : actual
                     }).report_interval,
                     seconds);
        assert.equal(reports.length, 11);
        assert.ok(
            reports.every((entry) => entry.minimumReportInterval === seconds &&
                                     entry.maximumReportInterval ===
                                         Math.max(300, seconds * 2)));
      }
    });

test('automatic cleaning accepts whole days and reads back the device setting',
     async () => {
       const definition =
           definitions.find((entry) => entry.model === 'SEN6x-Router');
       const control = definition.toZigbee.find(
           (entry) =>
               entry.key.includes('auto_clean_interval') && entry.convertSet);
       const writes = [];
       const reads = [];
       const device = {
         getEndpoint : () => ({
           write : async (...args) => writes.push(args),
           read : async (...args) => reads.push(args),
         })
       };
       const set = (value) =>
           control.convertSet(null, 'auto_clean_interval', value, {device});

       for (const invalid of [-1, 1.5, 255, '7', null]) {
         await assert.rejects(set(invalid));
       }

       for (const days of [7, 0]) {
         await set(days);
         assert.equal(receive(definition, 'sen6xSensor', {
                        cleanInterval : days
                      }).auto_clean_interval,
                      days);
       }

       assert.deepEqual(writes, [
         [ 'sen6xSensor', {cleanInterval : 7} ],
         [ 'sen6xSensor', {cleanInterval : 0} ]
       ]);
       assert.deepEqual(reads,
                        Array(2).fill([ 'sen6xSensor', [ 'cleanInterval' ] ]));
     });

test(
    'fan cleaning writes a single trigger only for a ready sensor',
    async () => {
      const definition =
          definitions.find((entry) => entry.model === 'SEN6x-Router');
      const control = definition.toZigbee.find(
          (entry) => entry.key.includes('manual_clean'));
      const writes = [];
      const device = {
        getEndpoint : (id) =>
            ({write : async (...args) => writes.push([ id, ...args ])})
      };
      const clean = (status, value) =>
          control.convertSet(null, 'manual_clean', value,
                             {device, state : {sensor_status : status}});
      await assert.rejects(clean('cleaning', 'START'));
      await assert.rejects(clean('ready', 'STOP'));
      await clean('ready', 'START');
      assert.deepEqual(writes, [ [ 1, 'sen6xSensor', {manualClean : 1} ] ]);
      assert.equal(
          receive(definition, 'sen6xSensor', {sensorState : 5}).particles_03_05,
          null);
    });

test(
    'particle status distinguishes missing data, live warnings and stored faults',
    () => {
      const report = (data) =>
          receive(definitions.at(-1), 'sen6xSensor', data).particle_status;
      assert.deepEqual([ 0, 1, 2, 3, 4, 5, 255 ].map(
                           (particleStatus) => report({particleStatus})),
                       [
                         'unavailable', 'partial', 'complete', 'fan_warning',
                         'fault_latched', 'status_unknown', null
                       ]);
      assert.equal(report({sensorState : 5, particleStatus : 2}),
                   'unavailable');
    });

test('module identity keeps serial and firmware separate from router firmware',
     () => {
       const definition = definitions.at(-1);
       const data = Buffer.alloc(34);
       data.writeUInt16BE(0x0211);
       data.write('A12345', 2);
       const identity = (sensorIdentity) =>
           receive(definition, 'sen6xSensor', {sensorIdentity});
       assert.deepEqual(identity(data),
                        {sensor_serial : 'A12345', sensor_firmware : '2.17'});
       data.writeUInt16BE(0xffff);
       assert.deepEqual(identity([...data ]),
                        {sensor_serial : 'A12345', sensor_firmware : null});
       assert.deepEqual(identity(data.subarray(1)),
                        {sensor_serial : null, sensor_firmware : null});
       assert.equal(
           receive(definition, 'sen6xSensor', {sensorState : 0}).sensor_serial,
           null);
     });

test(
    'device diagnostics distinguish fan speed, latched faults and missing status',
    () => {
      const definition =
          definitions.find((entry) => entry.model === 'SEN6x-Router');
      const report = (deviceStatus) =>
          receive(definition, 'sen6xSensor', {deviceStatus});
      assert.deepEqual(report(0),
                       {fan_speed_warning : false, sensor_errors : 'none'});
      assert.deepEqual(report(0x00200810),
                       {fan_speed_warning : true, sensor_errors : 'pm, fan'});
      assert.deepEqual(report(0x16c0), {
        fan_speed_warning : false,
        sensor_errors : 'co2_1, formaldehyde, co2_2, gas, temperature_humidity'
      });

      for (const invalid of [0xffffffff, null, -1]) {
        assert.deepEqual(report(invalid),
                         {fan_speed_warning : null, sensor_errors : null});
      }

      assert.equal(
          receive(definition, 'sen6xSensor', {sensorState : 0}).sensor_errors,
          null);
    });

test('reporting status follows the device during learning', () => {
  const definition = definitions.at(-1);
  const modes = [ 'CYCLIC', 'ADAPTIVE_LEARNING', 'ADAPTIVE' ];
  assert.deepEqual(exposesFor(definition).find(e => e.property === 'reporting_status').values, modes);
  for (const [reportingStatus, expected] of [...modes, null].entries()) {
    assert.deepEqual(receive(definition, 'sen6xSensor', {reportingStatus}),
                     {reporting_status : expected});
  }
});

test(
    'firmware schedules measurement reports in either mode and verifies settings',
    async () => {
      const definition = definitions.at(-1);
      const settings = {
        adaptiveReporting : 0,
        reportingStatus : 0,
        reportMaxInterval : 3600,
        reportLearningPeriod : 1440,
        reportInterval : 30
      };
      const reports = [];
      const endpoint = {
        read : async () => ({...settings}),
        write : async (cluster, data) => Object.assign(settings, data),
        bind : async () => {},
        configureReporting : async (cluster, config) =>
            reports.push({cluster, config}),
      };
      const device = {
        getEndpoint : () => endpoint,
        addCustomCluster : () => {},
        save : async () => {}
      };
      const set = (key, value) =>
          definition.toZigbee.find(item => item.key.includes(key))
              .convertSet(null, key, value, {device});

      for (const enabled of [false, true]) {
        await set('adaptive_reporting', enabled);
        reports.length = 0;
        await definition.configure(device, {});
        const measurements = reports.filter(r => r.cluster !== 'sen6xSensor');
        assert.equal(measurements.length, 11);
        assert.ok(measurements.every(r => r.config[0].maximumReportInterval ===
                                          65535));
        const status = reports.find(r => r.cluster === 'sen6xSensor');
        assert.ok(status.config.every(r => r.maximumReportInterval === 3600));
        assert.ok(status.config.some(r => r.attribute === 'reportingStatus'));
        assert.ok(!status.config.some(r => r.attribute === 'routerStatistics'));
        assert.ok(!exposesFor(definition).some(e => e.property === 'network_state'));
      }

      const learning = exposesFor(definition).find(e => e.property === 'report_learning_period');
      assert.equal(learning.category, 'diagnostic');
      assert.equal(learning.access, 5);
      assert.equal(definition.toZigbee.find(c => c.key.includes('report_learning_period')).convertSet, undefined);
      await set('report_max_interval', 1800);
      await set('report_interval', 60);
      assert.equal(reports.length, 12);
      const state = receive(definition, 'sen6xSensor', settings);
      assert.equal(state.adaptive_reporting, true);
      assert.equal(state.report_max_interval, 1800);
      assert.equal(state.report_learning_period, 1440);
      await set('report_interval', 3600); // Cyclic interval is independent of the adaptive heartbeat.
      await assert.rejects(set('adaptive_reporting', 'false'));
      await assert.rejects(set('report_max_interval', 299));
      endpoint.read = async () => ({reportInterval : 3600});
      await assert.rejects(set('report_max_interval', 1800), /did not confirm/);
    });

test('reporting setup distinguishes old firmware from a failed read',
     async () => {
       const definition = definitions.at(-1);
       let failure = new Zcl.StatusError(Zcl.Status.UNSUPPORTED_ATTRIBUTE);
       const reports = [];
       const endpoint = {
         bind : async () => {},
         read : async (cluster, attributes) => {
           if (attributes.includes('adaptiveReporting')) {
             throw failure;
           }
           return {reportInterval : 60};
         },
         configureReporting : async (cluster, [ config ]) =>
             reports.push({cluster, config}),
       };
       const device = {
         getEndpoint : () => endpoint,
         addCustomCluster : () => {},
         save : async () => {}
       };
       await definition.configure(device, {});
       assert.equal(reports.length, 12);
       for (const {config} of reports.slice(1)) {
         assert.equal(config.minimumReportInterval, 60);
         assert.equal(config.maximumReportInterval, 300);
       }

       reports.length = 0;
       failure = new Error('read timed out');
       await assert.rejects(definition.configure(device, {}), /read timed out/);
       assert.equal(reports.length, 0);
     });

test('reject corrupt reporting settings and failed writes', async () => {
  const definition = definitions.at(-1);
  const state = receive(definition, 'sen6xSensor', {
    adaptiveReporting : 255,
    reportLearningPeriod : 0,
    reportMaxInterval : 65535
  });
  assert.equal(state.adaptive_reporting, null);
  assert.equal(state.report_learning_period, null);
  assert.equal(state.report_max_interval, null);

  const device = {
    getEndpoint : () => ({
      read : async () => ({reportInterval : 30}),
      write : async () => { throw new Error('device unavailable'); }
    })
  };
  for (const [key, value] of [[ 'adaptive_reporting', true ],
                              [ 'report_max_interval', 1800 ]]) {
    const control = definition.toZigbee.find(item => item.key.includes(key));
    await assert.rejects(control.convertSet(null, key, value, {device}),
                         /device unavailable/);
  }
});


test('one universal converter shows only capabilities of the detected SEN6x model', () => {
  const definition = definitions.at(-1);
  let sensorModel;
  const endpoint = {
    getClusterAttributeValue: () => sensorModel,
    saveClusterAttributeKeyValue: (cluster, data) => { sensorModel = data.sensorModel; },
  };
  const device = {getEndpoint: () => endpoint};
  const names = () => exposesFor(definition, device).map(expose => expose.property);
  assert.ok(names().includes('formaldehyde')); // Undetected hardware: preserve discovery.
  const status = definition.fromZigbee.find(c => c.cluster === 'sen6xSensor');
  let changed = 0;
  const meta = {device, deviceExposesChanged: () => changed++};
  for (const [model, gas, co2, formaldehyde] of [
    [0, false, false, false], [1, false, true, false],
    [2, true, false, false], [3, true, true, false],
    [4, true, false, true], [5, true, true, true],
  ]) {
    sensorModel = model; // Herdsman can cache an attribute before calling convert.
    const message = {data: {sensorModel: model}, endpoint};
    status.convert(definition, message, null, {}, meta);
    assert.equal(names().includes('co2'), co2);
    assert.equal(names().includes('voc_index'), gas);
    assert.equal(names().includes('nox_index'), gas);
    assert.equal(names().includes('formaldehyde'), formaldehyde);
    assert.ok(names().includes('particles_03_05'));
    status.convert(definition, message, null, {}, meta);
    assert.equal(changed, model + 1); // No repeated expose rebuild on identical reports.
  }
  status.convert(definition, {data: {sensorModel: 255, sensorState: 0}, endpoint}, null, {}, meta);
  assert.equal(sensorModel, 5); // Preserve known capabilities while unplugged.
  assert.equal(changed, 6);
});

test('read-only learning duration also displays values from older firmware', () => {
  assert.equal(receive(definitions.at(-1), 'sen6xSensor', {reportLearningPeriod: 60})
                   .report_learning_period, 60);
  assert.equal(receive(definitions.at(-1), 'sen6xSensor', {reportLearningPeriod: 1440})
                   .report_learning_period, 1440);
});


test('universal configuration skips measurements absent from detected hardware', async () => {
  const definition = definitions.at(-1);
  for (const [sensorModel, gas, co2, formaldehyde] of [
    [0, false, false, false], [1, false, true, false],
    [2, true, false, false], [3, true, true, false],
    [4, true, false, true], [5, true, true, true],
  ]) {
    const reads = [];
    const endpoints = new Map();
    const device = {
      addCustomCluster: () => {}, save: async () => {},
      getEndpoint: id => {
        if (!endpoints.has(id)) endpoints.set(id, {
          ID: id, bind: async () => {}, configureReporting: async () => {},
          saveClusterAttributeKeyValue: () => {},
          read: async (cluster, attributes) => {
            reads.push({id, cluster, attributes});
            if (attributes.includes('adaptiveReporting')) return {adaptiveReporting: 1};
            if (attributes.includes('sensorModel')) return {sensorModel, reportInterval: 30};
            if (attributes.includes('reportingStatus')) return {reportingStatus: 1};
            return {};
          },
        });
        return endpoints.get(id);
      },
    };
    await definition.configure(device, {});
    assert.equal(reads.some(r => r.cluster === 'msCO2'), co2);
    assert.equal(reads.some(r => r.id === 5), gas);
    assert.equal(reads.some(r => r.id === 6), gas);
    assert.equal(reads.some(r => r.id === 7), formaldehyde);
    assert.ok(reads.some(r => r.id === 12));
  }
});


test('hot reload registers the custom cluster before reading new attributes', async () => {
  const definition = definitions.at(-1);
  let cluster;
  const device = {
    addCustomCluster: (name, value) => { cluster = value; },
    getEndpoint: () => ({read: async (name, attributes) => {
      assert.ok(cluster.attributes.reportingStatus);
      assert.deepEqual(attributes, ['reportingStatus']);
    }}),
  };
  const converter = definition.toZigbee.find(c => c.key.includes('reporting_status'));
  await converter.convertGet(null, 'reporting_status', {device});
});
